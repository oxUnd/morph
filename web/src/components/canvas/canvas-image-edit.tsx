import { useEffect, useRef, useState } from "react";
import { useManagedFile } from "@/hooks/use-managed-file";
import { useSessionStreams } from "@/hooks/use-session-stream";
import { api, errorMessage } from "@/lib/api";
import { type CanvasDocument, type CanvasItem, canvasFile } from "@/lib/canvas";
import { type CanvasFileItem, creativeStep, recordVersions } from "@/lib/canvas-creative";
import { mergeCanvas } from "@/lib/canvas-document";
import type { CanvasStore } from "@/lib/canvas-store";
import {
  type Crop,
  captureImage,
  captureName,
  fullCrop,
  normalizedCrop,
} from "@/lib/media-selection";
import { CanvasButton as Button } from "./canvas-button";

type Point = { x: number; y: number };
export function CanvasImageEdit({
  store,
  source,
  referenceId,
  onCreated,
  onClose,
}: {
  store: CanvasStore;
  source: CanvasFileItem;
  referenceId: string;
  onCreated: (id: string) => void;
  onClose: () => void;
}) {
  const dialog = useRef<HTMLDialogElement>(null);
  const image = useRef<HTMLImageElement>(null);
  const start = useRef<Point | null>(null);
  const { streamUrl, objectUrl, metadata, content } = useManagedFile(store.sessionId, source.file);
  const runner = useSessionStreams().get(store.sessionId).canvasWorkflow;
  const [operation, setOperation] = useState<"inpaint" | "crop" | "expand" | "remove_background">(
    "inpaint",
  );
  const [mode, setMode] = useState<"rectangle" | "brush">("rectangle");
  const [region, setRegion] = useState<Crop>(fullCrop);
  const [strokes, setStrokes] = useState<{ id: string; points: Point[] }[]>([]);
  const [direction, setDirection] = useState("");
  const [ready, setReady] = useState(false);
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState("");
  useEffect(() => {
    dialog.current?.showModal();
  }, []);
  function point(event: React.PointerEvent<HTMLDivElement>): Point {
    const rect = event.currentTarget.getBoundingClientRect();
    return {
      x: Math.max(0, Math.min(100, ((event.clientX - rect.left) / rect.width) * 100)),
      y: Math.max(0, Math.min(100, ((event.clientY - rect.top) / rect.height) * 100)),
    };
  }
  async function maskFile(): Promise<File> {
    const original = image.current;
    if (!original || original.naturalWidth * original.naturalHeight > 32_000_000)
      throw new Error(
        "Brush masks support source images up to 32 megapixels. Use a rectangle or resize a copy first.",
      );
    const canvas = document.createElement("canvas");
    canvas.width = original.naturalWidth;
    canvas.height = original.naturalHeight;
    const context = canvas.getContext("2d");
    if (!context) throw new Error("Mask drawing is unavailable.");
    context.fillStyle = "white";
    context.fillRect(0, 0, canvas.width, canvas.height);
    context.globalCompositeOperation = "destination-out";
    context.lineWidth = Math.max(2, canvas.width * 0.035);
    context.lineCap = "round";
    context.lineJoin = "round";
    for (const stroke of strokes) {
      context.beginPath();
      for (const [index, value] of stroke.points.entries()) {
        const x = (value.x * canvas.width) / 100,
          y = (value.y * canvas.height) / 100;
        if (index) context.lineTo(x, y);
        else context.moveTo(x, y);
      }
      context.stroke();
    }
    const blob = await new Promise<Blob>((resolve, reject) =>
      canvas.toBlob(
        (value) => (value ? resolve(value) : reject(new Error("Mask export failed."))),
        "image/png",
      ),
    );
    return new File([blob], captureName(source.file.name, "mask"), { type: "image/png" });
  }
  async function expansionFiles(): Promise<[File, File]> {
    const original = image.current;
    if (!original) throw new Error("Load the source image first.");
    const width = Math.ceil(original.naturalWidth * 1.5),
      height = Math.ceil(original.naturalHeight * 1.5);
    if (width * height > 32_000_000)
      throw new Error("Expanded images are limited to 32 megapixels. Resize a copy first.");
    const x = Math.floor((width - original.naturalWidth) / 2),
      y = Math.floor((height - original.naturalHeight) / 2);
    const result: File[] = [];
    for (const mask of [false, true]) {
      const canvas = document.createElement("canvas");
      canvas.width = width;
      canvas.height = height;
      const context = canvas.getContext("2d");
      if (!context) throw new Error("Image expansion is unavailable.");
      if (mask) {
        context.fillStyle = "white";
        context.fillRect(x, y, original.naturalWidth, original.naturalHeight);
      } else context.drawImage(original, x, y);
      const blob = await new Promise<Blob>((resolve, reject) =>
        canvas.toBlob(
          (value) => (value ? resolve(value) : reject(new Error("Expansion preparation failed."))),
          "image/png",
        ),
      );
      result.push(
        new File(
          [blob],
          captureName(source.file.name, mask ? "expansion-mask" : "expanded-source"),
          { type: "image/png" },
        ),
      );
    }
    return [result[0], result[1]];
  }
  async function apply() {
    const original = image.current;
    if (!original || !ready || busy) return;
    setBusy(true);
    setError("");
    try {
      if (runner.getSnapshot().running)
        throw new Error("Stop the current workflow before preparing another image edit.");
      if (store.getSnapshot().role !== "owner")
        throw new Error("Only the owner can create edited results.");
      if (operation === "inpaint" && !direction.trim())
        throw new Error("Describe the change inside the selected area.");
      if (region.width <= 0 || region.height <= 0)
        throw new Error("Select an area with positive width and height.");
      const snapshot = store.getSnapshot().document;
      let input = snapshot;
      const references = [referenceId];
      let maskId: string | undefined;
      if (operation === "inpaint" && mode === "brush") {
        if (!strokes.some((stroke) => stroke.points.length > 1))
          throw new Error("Paint the area to edit first.");
        const mask = await api.uploadFile(store.sessionId, await maskFile());
        maskId = crypto.randomUUID();
        const maskItem: CanvasItem = {
          id: maskId,
          kind: "file",
          file: canvasFile(mask),
          x: source.x,
          y: source.y + source.height + 32,
          width: 280,
          height: 240,
          title: "Edit mask",
        };
        input = { ...input, items: [...input.items, maskItem] };
        references.push(maskId);
      }
      if (operation === "expand") {
        const prepared = await expansionFiles();
        const uploaded = await Promise.all(
          prepared.map((file) => api.uploadFile(store.sessionId, file)),
        );
        const expandedId = crypto.randomUUID();
        maskId = crypto.randomUUID();
        input = {
          ...input,
          items: [
            ...input.items,
            ...uploaded.map(
              (file, index): CanvasItem => ({
                id: index ? (maskId as string) : expandedId,
                kind: "file",
                file: canvasFile(file),
                x: source.x + index * 300,
                y: source.y + source.height + 32,
                width: 280,
                height: 240,
                title: index ? "Expansion mask" : "Expanded source",
                provenance: { parent_id: source.id },
              }),
            ),
          ],
        };
        references.splice(0, references.length, expandedId, maskId);
      }
      const prompt =
        direction.trim() ||
        (operation === "crop"
          ? "Crop the selected region"
          : operation === "expand"
            ? "Extend the transparent border naturally, preserving every part of the central source image"
            : "Remove the background and preserve the subject");
      if (operation === "inpaint" && !direction.trim())
        throw new Error("Describe the change inside the selected area.");
      const next = creativeStep(input, references, "image", prompt);
      let updated: CanvasDocument = {
        ...next.document,
        items: next.document.items.map((item) =>
          item.id === next.id && item.kind === "generation"
            ? {
                ...item,
                settings: {
                  operation,
                  region,
                  source_width: original.naturalWidth,
                  source_height: original.naturalHeight,
                },
              }
            : item,
        ),
        edges: next.document.edges?.map((edge) =>
          edge.target === next.id
            ? { ...edge, role: edge.source === maskId ? ("mask" as const) : ("subject" as const) }
            : edge,
        ),
      };
      if (operation === "crop") {
        if (region.width < 0.1 || region.height < 0.1)
          throw new Error("Select a larger crop region.");
        const file = await captureImage(original, region, captureName(source.file.name, "crop"));
        const uploaded = await api.uploadFile(store.sessionId, file);
        updated = recordVersions(
          updated,
          next.id,
          [uploaded],
          "",
          `local-crop:${crypto.randomUUID()}`,
          prompt,
        );
        updated = {
          ...updated,
          items: updated.items.map((item) =>
            item.id === next.id && item.kind === "generation"
              ? { ...item, status: "completed" as const }
              : item,
          ),
        };
      }
      const merged = mergeCanvas(snapshot, updated, store.getSnapshot().document);
      if (merged.conflicts.length)
        throw new Error(
          "The source changed while preparing the edit. Reopen it and try again. Uploaded copies remain in Files.",
        );
      store.change(merged.document);
      if (store.getSnapshot().error) throw new Error(store.getSnapshot().error as string);
      onCreated(next.id);
      onClose();
      if (operation !== "crop") void runner.run([next.id]);
    } catch (failure) {
      setError(errorMessage(failure));
    } finally {
      setBusy(false);
    }
  }
  return (
    <dialog
      ref={dialog}
      aria-labelledby="canvas-image-edit-title"
      data-canvas-control
      onCancel={(event) => {
        event.preventDefault();
        if (!busy) onClose();
      }}
      className="m-auto w-[min(56rem,calc(100vw-2rem))] max-h-[90dvh] overflow-auto rounded border border-border bg-card p-4 text-foreground shadow-xl backdrop:bg-black/40"
    >
      <header className="mb-3 flex items-center justify-between">
        <h2 id="canvas-image-edit-title" className="text-sm font-medium">
          Edit image
        </h2>
        <Button variant="ghost" disabled={busy} onClick={onClose}>
          Close
        </Button>
      </header>
      <div className="mb-3 flex flex-wrap gap-2">
        <label className="text-xs">
          Action{" "}
          <select
            aria-label="Image edit action"
            value={operation}
            onChange={(event) => setOperation(event.target.value as typeof operation)}
            className="h-8 rounded border border-input bg-background px-2"
          >
            {(
              [
                ["inpaint", "Edit selected area"],
                ["crop", "Crop a copy"],
                ["expand", "Expand image"],
                ["remove_background", "Remove background"],
              ] as const
            ).map(([value, label]) => (
              <option key={value} value={value}>
                {label}
              </option>
            ))}
          </select>
        </label>
        {operation === "inpaint" && (
          <label className="text-xs">
            Selection{" "}
            <select
              aria-label="Image selection tool"
              value={mode}
              onChange={(event) => setMode(event.target.value as typeof mode)}
              className="h-8 rounded border border-input bg-background px-2"
            >
              <option value="rectangle">Rectangle</option>
              <option value="brush">Brush mask</option>
            </select>
          </label>
        )}
        <Button
          variant="outline"
          onClick={() => {
            setRegion(fullCrop);
            setStrokes([]);
          }}
        >
          Reset selection
        </Button>
      </div>
      <div className="flex justify-center overflow-auto bg-muted p-2">
        <div
          className="relative w-fit touch-none select-none"
          role="application"
          aria-label="Image region selection"
          onPointerDown={(event) => {
            if (!ready || busy) return;
            const value = point(event);
            start.current = value;
            event.currentTarget.setPointerCapture(event.pointerId);
            if (mode === "brush" && operation === "inpaint")
              setStrokes((strokes) => [...strokes, { id: crypto.randomUUID(), points: [value] }]);
          }}
          onPointerMove={(event) => {
            if (!start.current) return;
            const value = point(event);
            if (mode === "brush" && operation === "inpaint")
              setStrokes((strokes) => [
                ...strokes.slice(0, -1),
                {
                  id: strokes.at(-1)?.id ?? crypto.randomUUID(),
                  points: [...(strokes.at(-1)?.points ?? []), value],
                },
              ]);
            else setRegion(normalizedCrop(start.current, value));
          }}
          onPointerUp={() => {
            start.current = null;
          }}
          onPointerCancel={() => {
            start.current = null;
          }}
        >
          <img
            ref={image}
            src={streamUrl || objectUrl || undefined}
            alt={source.file.name}
            draggable={false}
            className="block h-auto max-h-[50dvh] w-auto max-w-full"
            onLoad={() => setReady(true)}
            onError={() => setError("This image could not be loaded for editing.")}
          />
          {(mode === "rectangle" || operation === "crop") && (
            <div
              className="pointer-events-none absolute border-2 border-primary bg-primary/15"
              style={{
                left: `${region.x}%`,
                top: `${region.y}%`,
                width: `${region.width}%`,
                height: `${region.height}%`,
              }}
            />
          )}
          {mode === "brush" && operation === "inpaint" && (
            <svg
              viewBox={`0 0 ${image.current?.naturalWidth ?? 100} ${image.current?.naturalHeight ?? 100}`}
              preserveAspectRatio="none"
              aria-hidden="true"
              className="pointer-events-none absolute inset-0 size-full"
            >
              {strokes.map((stroke) => (
                <polyline
                  key={stroke.id}
                  points={stroke.points
                    .map(
                      (point) =>
                        `${(point.x * (image.current?.naturalWidth ?? 100)) / 100},${(point.y * (image.current?.naturalHeight ?? 100)) / 100}`,
                    )
                    .join(" ")}
                  fill="none"
                  stroke="#14b8a6"
                  strokeOpacity="0.6"
                  strokeWidth={Math.max(2, (image.current?.naturalWidth ?? 100) * 0.035)}
                  strokeLinecap="round"
                  strokeLinejoin="round"
                />
              ))}
            </svg>
          )}
        </div>
      </div>
      {(metadata.isPending || content.isFetching) && !ready && (
        <p role="status" className="text-xs">
          Loading original image…
        </p>
      )}
      <fieldset className="my-3 grid grid-cols-4 gap-2 text-xs" disabled={busy}>
        {(["x", "y", "width", "height"] as const).map((key) => (
          <label key={key}>
            {key} (%)
            <input
              aria-label={`Image region ${key}`}
              type="number"
              min={0}
              max={100}
              step={0.1}
              value={Number(region[key].toFixed(2))}
              onChange={(event) => {
                const value = Math.max(0, Math.min(100, Number(event.target.value)));
                setRegion((region) => ({
                  ...region,
                  [key]: Math.min(
                    value,
                    key === "width"
                      ? 100 - region.x
                      : key === "height"
                        ? 100 - region.y
                        : key === "x"
                          ? 100 - region.width
                          : 100 - region.height,
                  ),
                }));
              }}
              className="mt-1 h-8 w-full rounded border border-input bg-background px-2"
            />
          </label>
        ))}
      </fieldset>
      {operation === "expand" && (
        <p className="text-xs text-muted-foreground">
          Adds 25% padding on every side, keeping the source centered. Requires an image adapter
          with pixel mask support.
        </p>
      )}
      {operation === "remove_background" && (
        <p className="text-xs text-muted-foreground">
          Creates a transparent PNG through a supported GPT image adapter.
        </p>
      )}
      {operation !== "crop" && (
        <textarea
          aria-label="Image edit direction"
          value={direction}
          maxLength={20000}
          onChange={(event) => setDirection(event.target.value)}
          placeholder="Describe the change to make…"
          className="h-20 w-full rounded border border-input bg-background p-2 text-sm"
        />
      )}
      <p className="my-2 text-xs text-muted-foreground">
        Creates a new step and keeps the original. Brush masks require a provider with pixel-mask
        support. Model edits use normal permissions and credits.
      </p>
      {error && (
        <p role="alert" className="my-2 text-xs text-destructive">
          {error}
        </p>
      )}
      <Button
        disabled={!ready || busy || metadata.isError || content.isError}
        onClick={() => void apply()}
      >
        {busy
          ? "Preparing…"
          : operation === "crop"
            ? "Save cropped version"
            : "Create edited version"}
      </Button>
    </dialog>
  );
}
