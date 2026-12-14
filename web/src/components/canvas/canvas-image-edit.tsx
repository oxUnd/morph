import { useQuery } from "@tanstack/react-query";
import {
  Brush,
  Crop as CropIcon,
  Eraser,
  Expand,
  ImageMinus,
  Loader2,
  MapPin,
  MessageSquarePlus,
  Plus,
  Redo2,
  Scan,
  SlidersHorizontal,
  Sparkles,
  Trash2,
  Undo2,
  X,
} from "lucide-react";
import { useEffect, useRef, useState, useSyncExternalStore } from "react";
import { Button } from "@/components/ui/button";
import { Textarea } from "@/components/ui/textarea";
import { useSessionStreams } from "@/hooks/use-session-stream";
import { api, errorMessage } from "@/lib/api";
import { type CanvasDocument, type CanvasItem, canvasFile } from "@/lib/canvas";
import {
  type CanvasFileItem,
  creativeStep,
  currentVersion,
  generationVersions,
  recordVersions,
  versionFile,
} from "@/lib/canvas-creative";
import { mergeCanvas } from "@/lib/canvas-document";
import type { CanvasStore } from "@/lib/canvas-store";
import {
  expansionRatio,
  expansionSize,
  type ImageAnnotation,
  type ImageSelection,
  imageRatios,
  initialImageSelection,
  overlappingAnnotations,
  paintImageMask,
  ratioCrop,
} from "@/lib/image-editor";
import { type Crop, captureImage, captureName, fullCrop } from "@/lib/media-selection";
import { cn } from "@/lib/utils";
import { CanvasInput, CanvasSummary } from "./canvas-fields";
import { CanvasSelect } from "./canvas-select";
import { ImageEditorStage } from "./image-editor-stage";

type EditAction = "inpaint" | "erase" | "crop" | "expand" | "remove_background" | "annotate";
const tools = [
  { id: "inpaint", label: "Edit area", icon: Sparkles },
  { id: "annotate", label: "Annotations", icon: MessageSquarePlus },
  { id: "erase", label: "Remove object", icon: Eraser },
  { id: "crop", label: "Crop", icon: CropIcon },
  { id: "expand", label: "Expand", icon: Expand },
  { id: "remove_background", label: "Background", icon: ImageMinus },
] as const;

async function sourceDigest(blob: Blob): Promise<string> {
  if (blob.size > 64 * 1024 * 1024)
    throw new Error("Image editing supports source files up to 64 MiB. Resize a copy first.");
  const digest = await crypto.subtle.digest("SHA-256", await blob.arrayBuffer());
  return Array.from(new Uint8Array(digest), (value) => value.toString(16).padStart(2, "0")).join(
    "",
  );
}

export function CanvasImageEdit({
  store,
  source: initialSource,
  referenceId,
  onCreated,
  onClose,
  onContinue,
}: {
  store: CanvasStore;
  source: CanvasFileItem;
  referenceId: string;
  onCreated: (id: string) => void;
  onClose: () => void;
  onContinue?: (file: CanvasFileItem, ownerId: string) => void;
}) {
  const [source] = useState(() => structuredClone(initialSource));
  const [originalModelKey] = useState(() => {
    const boardDocument = store.getSnapshot().document;
    const node = boardDocument.items.find((item) => item.id === referenceId);
    const parameters = source.file.generation?.parameters;
    if (node?.kind === "generation") {
      const versionSettings = generationVersions(boardDocument, node).find(
        (version) => version.file_id === source.id,
      )?.settings;
      if (versionSettings !== undefined)
        return typeof versionSettings.model_key === "string" ? versionSettings.model_key : "";
      return typeof parameters?.model_key === "string"
        ? parameters.model_key
        : (node.settings?.model_key ?? "");
    }
    return typeof parameters?.model_key === "string" ? parameters.model_key : "";
  });
  const [modelKey, setModelKey] = useState(originalModelKey);
  const models = useQuery({
    queryKey: ["canvas-models", store.sessionId],
    queryFn: () => api.canvasModels(store.sessionId),
    enabled: store.getSnapshot().serverRuns,
    staleTime: 60_000,
    retry: false,
  });
  const [root, setRoot] = useState<HTMLElement | null>(null);
  useEffect(() => {
    if (!root) return;
    const previous = document.activeElement as HTMLElement | null;
    root.querySelector<HTMLButtonElement>('[aria-label="Close image editor"]')?.focus();
    return () => {
      if (previous?.isConnected) previous.focus();
    };
  }, [root]);
  const image = useRef<HTMLImageElement>(null);
  const [dimensions, setDimensions] = useState({ width: 1200, height: 800 });
  const [snapshotId] = useState(() => crypto.randomUUID());
  const frozenRequest = useRef<Promise<{ blob: Blob; sha256: string }> | null>(null);
  const content = useQuery({
    queryKey: ["canvas-edit-original", snapshotId],
    queryFn: () => {
      frozenRequest.current ??= api
        .fileContent(store.sessionId, source.file)
        .then(async (blob) => ({
          blob,
          sha256: await sourceDigest(blob),
        }));
      return frozenRequest.current;
    },
    staleTime: Number.POSITIVE_INFINITY,
    gcTime: 0,
    refetchOnWindowFocus: false,
    refetchOnReconnect: false,
    retry: false,
  });
  const [objectUrl, setObjectUrl] = useState("");
  useEffect(() => {
    if (!content.data) return;
    const url = URL.createObjectURL(content.data.blob);
    setObjectUrl(url);
    return () => URL.revokeObjectURL(url);
  }, [content.data]);
  const runner = useSessionStreams().get(store.sessionId).canvasWorkflow;
  const progress = useSyncExternalStore(runner.subscribe, runner.getSnapshot);
  const [action, setAction] = useState<EditAction>("inpaint");
  const operation = action === "erase" || action === "annotate" ? "inpaint" : action;
  const [mode, setMode] = useState<"rectangle" | "brush">("rectangle");
  const [selection, setSelection] = useState<ImageSelection>(() =>
    structuredClone(initialImageSelection),
  );
  const [past, setPast] = useState<ImageSelection[]>([]);
  const [future, setFuture] = useState<ImageSelection[]>([]);
  const [brushSize, setBrushSize] = useState(3.5);
  const [erasing, setErasing] = useState(false);
  const [ratio, setRatio] = useState("free");
  const [showMask, setShowMask] = useState(true);
  const [directions, setDirections] = useState<Partial<Record<EditAction, string>>>({});
  const direction = directions[action] ?? "";
  const setDirection = (value: string) =>
    setDirections((current) => ({ ...current, [action]: value }));
  const [createdId, setCreatedId] = useState<string | null>(null);
  const [compare, setCompare] = useState(false);
  const [locate, setLocate] = useState<{ region: Crop; version: number }>();
  const boardDocument = store.getSnapshot().document;
  const [guides, setGuides] = useState<string[]>([]);
  const canGuide = action === "annotate" || (operation === "inpaint" && mode === "rectangle");
  const guideOptions = boardDocument.items.filter(
    (item): item is CanvasFileItem =>
      item.kind === "file" &&
      item.file.mime.startsWith("image/") &&
      (item.file.root !== source.file.root || item.file.path !== source.file.path),
  );
  const created = boardDocument.items.find((item) => item.id === createdId);
  const versions = created?.kind === "generation" ? generationVersions(boardDocument, created) : [];
  const [reviewId, setReviewId] = useState<string>();
  const reviewed =
    versions.find((version) => version.id === reviewId) ??
    (created?.kind === "generation" ? currentVersion(boardDocument, created) : undefined);
  const result = reviewed ? versionFile(boardDocument, reviewed) : undefined;
  const resultContent = useQuery({
    queryKey: ["image-edit-result", store.sessionId, reviewed?.id],
    queryFn: () => api.fileContent(store.sessionId, (result as CanvasFileItem).file),
    enabled: !!result,
    retry: false,
  });
  const [resultUrl, setResultUrl] = useState("");
  useEffect(() => {
    if (!resultContent.data) {
      setResultUrl("");
      return;
    }
    const url = URL.createObjectURL(resultContent.data);
    setResultUrl(url);
    return () => URL.revokeObjectURL(url);
  }, [resultContent.data]);
  const editingRun =
    !!createdId &&
    progress.running &&
    (progress.active.includes(createdId) ||
      progress.steps.some((step) => step.node_id === createdId));
  function remember() {
    setPast((value) => [...value.slice(-49), structuredClone(selection)]);
    setFuture([]);
  }
  function undo() {
    const previous = past.at(-1);
    if (!previous) return;
    setFuture((value) => [selection, ...value]);
    setSelection(previous);
    setPast((value) => value.slice(0, -1));
  }
  function redo() {
    const next = future[0];
    if (!next) return;
    setPast((value) => [...value, selection]);
    setSelection(next);
    setFuture((value) => value.slice(1));
  }
  function chooseAction(next: EditAction) {
    setAction(next);
    if (next === "annotate") setMode("rectangle");
    setRatio("free");
    setError("");
    if (next === "crop" && !selection.region)
      setSelection((value) => ({ ...value, region: fullCrop }));
  }
  function selectAnnotation(note: ImageAnnotation, locateRegion = false) {
    setSelection((value) => ({ ...value, activeAnnotation: note.id }));
    if (locateRegion)
      setLocate((value) => ({ region: note.region, version: (value?.version ?? 0) + 1 }));
  }
  function addAnnotation() {
    if (selection.annotations.length >= 8) return;
    const offset = selection.annotations.length * 3;
    const note: ImageAnnotation = {
      id: crypto.randomUUID(),
      region: { x: 45 + offset, y: 45 + offset, width: 10, height: 10 },
      label: "",
    };
    remember();
    setSelection((value) => ({
      ...value,
      activeAnnotation: note.id,
      annotations: value.annotations.length < 8 ? [...value.annotations, note] : value.annotations,
    }));
    setLocate((value) => ({ region: note.region, version: (value?.version ?? 0) + 1 }));
  }
  const [ready, setReady] = useState(false);
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState("");
  const choices = models.data?.model_catalog.image ?? [];
  const selectedModel = choices.find((choice) => choice.key === modelKey);
  const guideLimit = Math.max(
    0,
    Math.min(
      selectedModel?.controls?.max_reference_images ?? 10,
      selectedModel?.controls?.max_total_references ?? 16,
    ) - 1,
  );
  const guideOverflow = canGuide && guides.length > guideLimit;
  const supports = (choice: (typeof choices)[number]) =>
    choice.configured &&
    choice.controls?.supports_edit === true &&
    choice.controls.max_reference_images !== 0 &&
    choice.controls.max_total_references !== 0 &&
    (!(operation === "expand" || (operation === "inpaint" && mode === "brush")) ||
      choice.controls.supports_mask === true) &&
    (operation !== "remove_background" || choice.controls.supports_background === true);
  const unavailable = operation !== "crop" && (!selectedModel || !supports(selectedModel));
  async function maskFile(): Promise<File> {
    const original = image.current;
    if (!original || original.naturalWidth * original.naturalHeight > 32_000_000)
      throw new Error(
        "Brush masks support source images up to 32 megapixels. Resize a copy first.",
      );
    const canvas = document.createElement("canvas");
    canvas.width = original.naturalWidth;
    canvas.height = original.naturalHeight;
    const context = canvas.getContext("2d");
    if (!context) throw new Error("Mask drawing is unavailable.");
    paintImageMask(context, dimensions, selection.strokes);
    if (
      !context
        .getImageData(0, 0, canvas.width, canvas.height)
        .data.some((value, index) => index % 4 === 3 && value < 128)
    )
      throw new Error("Paint an area to edit before generating.");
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
    const { width, height, x, y } = expansionSize(dimensions, selection.padding);
    if (width * height > 32_000_000)
      throw new Error("Expanded images are limited to 32 megapixels. Resize a copy first.");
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
    if (!original || !ready || !content.data || busy) return;
    setBusy(true);
    setError("");
    try {
      if (runner.getSnapshot().running)
        throw new Error("Stop the current workflow before preparing another image edit.");
      if (store.getSnapshot().role !== "owner")
        throw new Error("Only the owner can create edited results.");
      if (operation !== "crop" && unavailable)
        throw new Error("Choose a configured model that supports this edit before continuing.");
      if (action === "inpaint" && !direction.trim())
        throw new Error("Describe the change inside the selected area.");
      const region = selection.region ?? fullCrop;
      if (
        action === "annotate" &&
        (!selection.annotations.length ||
          selection.annotations.length > 8 ||
          selection.annotations.some(
            (note) => !note.label.trim() || note.region.width < 0.001 || note.region.height < 0.001,
          ))
      )
        throw new Error("Add up to eight regions and describe the change for each one.");
      if (
        ((operation === "inpaint" && mode === "rectangle" && action !== "annotate") ||
          operation === "crop") &&
        (!selection.region || region.width <= 0 || region.height <= 0)
      )
        throw new Error("Draw an area on the image first.");
      if (
        operation === "expand" &&
        expansionSize(dimensions, selection.padding).width *
          expansionSize(dimensions, selection.padding).height <=
          dimensions.width * dimensions.height
      )
        throw new Error("Drag an edge outward to add space.");
      const snapshot = store.getSnapshot().document;
      const retained = snapshot.items.find((item) => item.id === source.id);
      if (
        retained?.kind !== "file" ||
        JSON.stringify(retained.file) !== JSON.stringify(source.file)
      )
        throw new Error("The selected source file changed or was removed. Reopen the editor.");
      let input = snapshot;
      let sourceSha256 = content.data.sha256;
      const references = [source.id];
      if (guideOverflow) throw new Error("Remove excess reference images or change model.");
      if (canGuide) {
        for (const id of guides) {
          const guide = snapshot.items.find((item) => item.id === id);
          if (guide?.kind !== "file" || !guide.file.mime.startsWith("image/"))
            throw new Error("A reference image is unavailable. Reopen the editor.");
          references.push(id);
        }
      }
      let maskId: string | undefined;
      if (operation === "inpaint" && mode === "brush" && action !== "annotate") {
        if (!selection.strokes.some((stroke) => !stroke.erase && stroke.points.length))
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
        sourceSha256 = await sourceDigest(prepared[0]);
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
        (action === "annotate"
          ? direction.trim() ||
            `Apply all numbered region edits (${selection.annotations.length} regions).`
          : action === "erase"
            ? `Remove the selected object and fill the selected area naturally using its surroundings. ${direction.trim()}`
            : direction.trim()) ||
        (operation === "crop"
          ? "Crop the selected region"
          : operation === "expand"
            ? "Extend the transparent padding naturally, preserving every opaque source pixel"
            : "Remove the background and preserve the subject");
      if (action === "inpaint" && !direction.trim())
        throw new Error("Describe the change inside the selected area.");
      const next = creativeStep(input, references, "image", prompt);
      let updated: CanvasDocument = {
        ...next.document,
        items: next.document.items.map((item) =>
          item.id === next.id && item.kind === "generation"
            ? {
                ...item,
                settings: {
                  ...(modelKey ? { model_key: modelKey } : {}),
                  operation,
                  ...(action === "annotate"
                    ? {
                        edits: selection.annotations.map((note, index) => ({
                          id: String(index + 1),
                          region: note.region,
                          label: note.label.trim(),
                        })),
                      }
                    : { region }),
                  source_sha256: sourceSha256,
                  source_width:
                    operation === "expand"
                      ? expansionSize(dimensions, selection.padding).width
                      : original.naturalWidth,
                  source_height:
                    operation === "expand"
                      ? expansionSize(dimensions, selection.padding).height
                      : original.naturalHeight,
                },
              }
            : item,
        ),
        edges: [
          ...(input.edges ?? []),
          ...references.map((id) => {
            const edge = next.document.edges?.find(
              (item) => item.target === next.id && item.source === id,
            );
            if (!edge) throw new Error("A selected image is no longer on the canvas.");
            const role =
              id === maskId
                ? ("mask" as const)
                : id === references[0]
                  ? ("subject" as const)
                  : ("reference" as const);
            return { ...edge, role };
          }),
        ],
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
      const latest = store.getSnapshot().document;
      const latestSource = latest.items.find((item) => item.id === source.id);
      if (
        latestSource?.kind !== "file" ||
        JSON.stringify(latestSource.file) !== JSON.stringify(source.file)
      )
        throw new Error(
          "The selected source file changed while preparing the edit. Reopen the editor. Uploaded copies remain in Files.",
        );
      const merged = mergeCanvas(snapshot, updated, latest);
      if (merged.conflicts.length)
        throw new Error(
          "The source changed while preparing the edit. Reopen it and try again. Uploaded copies remain in Files.",
        );
      store.change(merged.document);
      if (store.getSnapshot().error) throw new Error(store.getSnapshot().error as string);
      setCreatedId(next.id);
      onCreated(next.id);
      if (operation !== "crop")
        void runner.run([next.id]).catch((failure) => setError(errorMessage(failure)));
    } catch (failure) {
      setError(errorMessage(failure));
    } finally {
      setBusy(false);
    }
  }
  const activeAnnotation = selection.annotations.find(
    (note) => note.id === selection.activeAnnotation,
  );
  const region = action === "annotate" ? activeAnnotation?.region : selection.region;
  const cropWidth = Math.round((dimensions.width * (region?.width ?? 100)) / 100);
  const cropHeight = Math.round((dimensions.height * (region?.height ?? 100)) / 100);
  const cropScale = Math.min(1, 4096 / Math.max(cropWidth, cropHeight));
  const expanded = expansionSize(dimensions, selection.padding);
  const selecting =
    action === "inpaint" || action === "erase" || action === "crop" || action === "annotate";
  const selected =
    action === "annotate"
      ? selection.annotations.length > 0 &&
        selection.annotations.every(
          (note) => note.label.trim() && note.region.width >= 0.001 && note.region.height >= 0.001,
        )
      : mode === "brush" && action !== "crop"
        ? selection.strokes.some((stroke) => !stroke.erase && stroke.points.length)
        : !!region && region.width > 0 && region.height > 0;
  const overlaps = overlappingAnnotations(selection.annotations);
  const invalid =
    !ready ||
    !content.data ||
    busy ||
    editingRun ||
    !!createdId ||
    content.isError ||
    unavailable ||
    guideOverflow ||
    (selecting && !selected) ||
    (action === "inpaint" && !direction.trim());
  const sourceOwner = boardDocument.items.find((item) => item.id === referenceId);
  const sourceVersions =
    sourceOwner?.kind === "generation" ? generationVersions(boardDocument, sourceOwner) : [];
  const sourceOrdinal = sourceVersions.findIndex((version) => version.file_id === source.id) + 1;
  return (
    <section
      ref={setRoot}
      role="dialog"
      aria-modal="false"
      aria-labelledby="canvas-image-edit-title"
      data-canvas-control
      className="@container/editor absolute inset-0 z-50 flex min-h-0 min-w-0 flex-col bg-background text-foreground"
      onKeyDown={(event) => {
        event.stopPropagation();
        if (
          event.key === "Escape" &&
          !(event.target as HTMLElement).closest('[role="listbox"]') &&
          !busy
        )
          onClose();
        if (
          (event.metaKey || event.ctrlKey) &&
          event.key.toLowerCase() === "z" &&
          !(event.target as HTMLElement).closest("input,textarea")
        ) {
          event.preventDefault();
          if (event.shiftKey) redo();
          else undo();
        }
      }}
    >
      <header className="flex shrink-0 items-center gap-3 border-b border-border px-4 py-3">
        <span className="flex size-9 shrink-0 items-center justify-center rounded-xl bg-primary/10 text-primary">
          <Sparkles className="size-4" />
        </span>
        <div className="min-w-0 flex-1">
          <h2 id="canvas-image-edit-title" className="text-sm font-semibold">
            Edit image
          </h2>
          <p className="truncate text-xs text-muted-foreground" title={source.file.name}>
            {source.file.name}
            {sourceOrdinal > 0 ? ` · Version ${sourceOrdinal}` : ""} · {dimensions.width} ×{" "}
            {dimensions.height}
          </p>
        </div>
        <Button
          type="button"
          size="icon"
          variant="ghost"
          aria-label="Undo image selection"
          disabled={!past.length || busy || !!createdId}
          onClick={undo}
          className="size-8"
        >
          <Undo2 className="size-4" />
        </Button>
        <Button
          type="button"
          size="icon"
          variant="ghost"
          aria-label="Redo image selection"
          disabled={!future.length || busy || !!createdId}
          onClick={redo}
          className="size-8"
        >
          <Redo2 className="size-4" />
        </Button>
        <Button
          type="button"
          size="icon"
          variant="ghost"
          aria-label="Close image editor"
          disabled={busy}
          onClick={onClose}
          className="size-8"
        >
          <X className="size-4" />
        </Button>
      </header>
      <div
        role="toolbar"
        aria-label="Image editing tools"
        className="flex shrink-0 gap-1 overflow-x-auto border-b border-border px-3 py-2"
      >
        {tools.map((tool) => (
          <Button
            key={tool.id}
            type="button"
            variant={action === tool.id ? "secondary" : "ghost"}
            size="sm"
            aria-pressed={action === tool.id}
            disabled={busy || !!createdId}
            onClick={() => chooseAction(tool.id)}
            className="h-9 shrink-0 gap-2 rounded-lg px-3 text-xs"
          >
            <tool.icon className="size-4" />
            {tool.label}
          </Button>
        ))}
      </div>
      <div className="flex min-h-0 flex-1 flex-col @min-[700px]/editor:flex-row">
        <ImageEditorStage
          image={image}
          url={objectUrl}
          name={source.file.name}
          size={dimensions}
          action={action}
          mode={mode}
          selection={showMask ? selection : { ...selection, strokes: [] }}
          setSelection={setSelection}
          remember={remember}
          brushSize={brushSize}
          erasing={erasing}
          ratio={ratio}
          busy={busy || !!createdId}
          onLoad={() => {
            if (image.current) {
              setDimensions({
                width: image.current.naturalWidth,
                height: image.current.naturalHeight,
              });
              setReady(true);
            }
          }}
          onError={() => setError("This image could not be loaded for editing.")}
          resultUrl={resultUrl}
          compare={compare}
          locate={action === "annotate" ? locate : undefined}
        />
        <aside
          aria-label="Image edit settings"
          className="max-h-[42%] shrink-0 overflow-y-auto border-t border-border bg-card p-4 @min-[700px]/editor:max-h-none @min-[700px]/editor:w-72 @min-[700px]/editor:border-l @min-[700px]/editor:border-t-0"
        >
          <div className="mb-4">
            <h3 className="text-sm font-medium">
              {createdId ? "Review your edit" : tools.find((tool) => tool.id === action)?.label}
            </h3>
            <p className="mt-1 text-xs leading-relaxed text-muted-foreground">
              {createdId
                ? "Your source stays unchanged. Results are retained on the canvas."
                : action === "annotate"
                  ? "Draw a box or click to add a numbered region. Give each region its own instruction."
                  : action === "crop"
                    ? "Frame the image. Drag the corners or choose a ratio."
                    : action === "expand"
                      ? "Drag an outer edge to create space for the image to grow."
                      : action === "remove_background"
                        ? "Keep the subject and create a transparent background."
                        : "Select what to change. Everything outside your selection stays unchanged."}
            </p>
          </div>
          {!createdId && (
            <>
              {action === "annotate" && (
                <div className="mb-4 space-y-3">
                  <Button
                    type="button"
                    variant="outline"
                    size="sm"
                    className="h-9 w-full gap-2"
                    disabled={busy || selection.annotations.length >= 8}
                    onClick={addAnnotation}
                  >
                    <Plus className="size-4" />
                    Add annotation{" "}
                    <span className="ml-auto tabular-nums text-muted-foreground">
                      {selection.annotations.length}/8
                    </span>
                  </Button>
                  {!selection.annotations.length && (
                    <p className="rounded-lg border border-dashed border-border p-3 text-xs leading-relaxed text-muted-foreground">
                      Mark an area on the image, then describe its change here. You can also add a
                      region with the button above.
                    </p>
                  )}
                  <ol aria-label="Image annotations" className="space-y-3">
                    {selection.annotations.map((note, index) => (
                      <li
                        key={note.id}
                        className={cn(
                          "rounded-xl border bg-background p-3",
                          selection.activeAnnotation === note.id
                            ? "border-primary/60 shadow-sm"
                            : "border-border",
                        )}
                      >
                        <div className="mb-2 flex items-center gap-1">
                          <Button
                            variant="ghost"
                            type="button"
                            aria-label={`Locate annotation ${index + 1}`}
                            onClick={() => selectAnnotation(note, true)}
                            className="flex h-auto min-w-0 flex-1 px-0 py-0 items-center gap-2 rounded-md text-left text-xs font-medium outline-none focus-visible:ring-2 focus-visible:ring-ring"
                          >
                            <span className="flex size-6 shrink-0 items-center justify-center rounded-full bg-primary text-primary-foreground">
                              {index + 1}
                            </span>
                            Region {index + 1}
                            <MapPin className="ml-auto size-3.5 text-muted-foreground" />
                          </Button>
                          <Button
                            type="button"
                            size="icon"
                            variant="ghost"
                            className="size-7"
                            aria-label={`Remove annotation ${index + 1}`}
                            disabled={busy}
                            onClick={() => {
                              remember();
                              setSelection((value) => {
                                const annotations = value.annotations.filter(
                                  (item) => item.id !== note.id,
                                );
                                return {
                                  ...value,
                                  annotations,
                                  activeAnnotation:
                                    value.activeAnnotation === note.id
                                      ? annotations[0]?.id
                                      : value.activeAnnotation,
                                };
                              });
                              setLocate(undefined);
                            }}
                          >
                            <Trash2 className="size-3.5" />
                          </Button>
                        </div>
                        <Textarea
                          aria-label={`Instruction for annotation ${index + 1}`}
                          disabled={busy}
                          maxLength={2000}
                          value={note.label}
                          placeholder="What should change in this area?"
                          onFocus={() => {
                            remember();
                            selectAnnotation(note);
                          }}
                          onChange={(event) => {
                            const label = event.target.value;
                            setSelection((value) => ({
                              ...value,
                              annotations: value.annotations.map((item) =>
                                item.id === note.id ? { ...item, label } : item,
                              ),
                            }));
                          }}
                          className="h-20 w-full resize-none rounded-lg border border-input bg-background px-2.5 py-2 text-xs leading-relaxed outline-none focus-visible:ring-2 focus-visible:ring-ring"
                        />
                      </li>
                    ))}
                  </ol>
                  {overlaps.length > 0 && (
                    <p
                      role="status"
                      className="text-xs leading-relaxed text-amber-700 dark:text-amber-400"
                    >
                      Regions {overlaps.join(", ")} overlap. Their instructions will be interpreted
                      together; separate conflicting changes if needed.
                    </p>
                  )}
                </div>
              )}
              {(action === "inpaint" || action === "erase") && (
                <div className="mb-4 space-y-3">
                  <div className="grid grid-cols-2 gap-1 rounded-lg bg-muted p-1">
                    {(["rectangle", "brush"] as const).map((tool) => (
                      <Button
                        variant="ghost"
                        key={tool}
                        type="button"
                        aria-label={
                          tool === "rectangle" ? "Rectangle selection" : "Brush selection"
                        }
                        aria-pressed={mode === tool}
                        onClick={() => setMode(tool)}
                        className={cn(
                          "flex items-center justify-center gap-2 rounded-md p-2 text-xs",
                          mode === tool && "bg-background shadow-sm",
                        )}
                      >
                        {tool === "rectangle" ? (
                          <Scan className="size-4" />
                        ) : (
                          <Brush className="size-4" />
                        )}
                        {tool === "rectangle" ? "Rectangle" : "Brush"}
                      </Button>
                    ))}
                  </div>
                  {mode === "brush" && (
                    <>
                      <label className="block text-xs">
                        Brush size{" "}
                        <span className="float-right tabular-nums text-muted-foreground">
                          {Math.round((dimensions.width * brushSize) / 100)} px
                        </span>
                        <CanvasInput
                          type="range"
                          aria-label="Brush size"
                          min="0.25"
                          max="15"
                          step="0.25"
                          value={brushSize}
                          onChange={(event) => setBrushSize(Number(event.target.value))}
                          className="mt-2 w-full accent-primary"
                        />
                      </label>
                      <div className="flex gap-2">
                        <Button
                          type="button"
                          size="sm"
                          variant={erasing ? "outline" : "secondary"}
                          aria-pressed={!erasing}
                          onClick={() => setErasing(false)}
                        >
                          Add
                        </Button>
                        <Button
                          type="button"
                          size="sm"
                          variant={erasing ? "secondary" : "outline"}
                          aria-pressed={erasing}
                          onClick={() => setErasing(true)}
                        >
                          <Eraser className="size-3" />
                          Subtract
                        </Button>
                      </div>
                      <label className="flex items-center gap-2 text-xs">
                        <CanvasInput
                          type="checkbox"
                          checked={showMask}
                          onChange={(event) => setShowMask(event.target.checked)}
                        />
                        Show selection
                      </label>
                    </>
                  )}
                </div>
              )}
              {action === "crop" && (
                <div className="mb-4 block space-y-2 text-xs">
                  <label htmlFor="image-editor-crop-ratio">Aspect ratio</label>
                  <CanvasSelect
                    id="image-editor-crop-ratio"
                    aria-label="Crop aspect ratio"
                    portalContainer={root}
                    value={ratio}
                    options={imageRatios}
                    onValueChange={(value) => {
                      remember();
                      setRatio(value);
                      setSelection((current) => ({
                        ...current,
                        region: ratioCrop(dimensions, value),
                      }));
                    }}
                  />
                  <span className="block text-muted-foreground">
                    Output {Math.round(cropWidth * cropScale)} ×{" "}
                    {Math.round(cropHeight * cropScale)} px · PNG
                    {cropScale < 1 ? " · limited to 4096 px" : ""}
                  </span>
                </div>
              )}
              {action === "expand" && (
                <div className="mb-4 space-y-3">
                  <CanvasSelect
                    aria-label="Expansion aspect ratio"
                    portalContainer={root}
                    value={ratio}
                    options={imageRatios}
                    onValueChange={(value) => {
                      remember();
                      setRatio(value);
                      setSelection((current) => ({
                        ...current,
                        padding:
                          value === "free"
                            ? initialImageSelection.padding
                            : expansionRatio(dimensions, value),
                      }));
                    }}
                  />
                  <div className="grid grid-cols-2 gap-2">
                    {(["left", "top", "right", "bottom"] as const).map((side) => (
                      <label key={side} className="text-xs capitalize">
                        {side} (%)
                        <CanvasInput
                          aria-label={`Expansion ${side}`}
                          type="number"
                          min="0"
                          max="200"
                          step="1"
                          value={Math.round(selection.padding[side])}
                          onChange={(event) => {
                            const amount = Math.max(0, Math.min(200, Number(event.target.value)));
                            remember();
                            setRatio("free");
                            setSelection((value) => ({
                              ...value,
                              padding: {
                                ...value.padding,
                                [side]: amount,
                              },
                            }));
                          }}
                          className="mt-1 h-9 w-full rounded-md border border-input bg-background px-2"
                        />
                      </label>
                    ))}
                  </div>
                  <p className="text-xs text-muted-foreground">
                    Output {expanded.width} × {expanded.height} px
                  </p>
                </div>
              )}
              {guideOverflow && (
                <p role="alert" className="mb-2 text-xs text-destructive">
                  Remove {guides.length - guideLimit} reference image
                  {guides.length - guideLimit === 1 ? "" : "s"} or change model.
                </p>
              )}
              {canGuide && guideOptions.length > 0 && (
                <details className="mb-4 rounded-lg border border-border p-3 text-xs">
                  <CanvasSummary>
                    Reference images · {guides.length}/{guideLimit}
                  </CanvasSummary>
                  <p className="my-2 text-muted-foreground">
                    Edit image#1 ({source.file.name}). Mention image#2 and later references in your
                    instructions.
                  </p>
                  <div className="max-h-40 space-y-1 overflow-auto">
                    {guideOptions.map(({ id, file }) => {
                      const index = guides.indexOf(id);
                      return (
                        <label key={id} className="flex min-h-7 items-center gap-2">
                          <CanvasInput
                            type="checkbox"
                            checked={index >= 0}
                            disabled={index < 0 && guides.length >= guideLimit}
                            onChange={() =>
                              setGuides((ids) =>
                                ids.includes(id)
                                  ? ids.filter((value) => value !== id)
                                  : [...ids, id],
                              )
                            }
                          />
                          {index >= 0 && <span className="text-primary">image#{index + 2}</span>}
                          <span className="truncate" title={file.path}>
                            {file.name}
                          </span>
                        </label>
                      );
                    })}
                  </div>
                </details>
              )}
              {selecting && (
                <Button
                  type="button"
                  size="sm"
                  variant="outline"
                  className="mb-4 w-full"
                  onClick={() => {
                    remember();
                    setSelection((value) => ({
                      ...value,
                      region: action === "crop" ? fullCrop : null,
                      strokes: [],
                      ...(action === "annotate"
                        ? { annotations: [], activeAnnotation: undefined }
                        : {}),
                    }));
                  }}
                >
                  Clear selection
                </Button>
              )}
              {selecting && (mode !== "brush" || action === "crop") && (
                <details className="mb-4 rounded-lg border border-border p-3">
                  <CanvasSummary>Precise selection</CanvasSummary>
                  <div className="mt-3 grid grid-cols-2 gap-2">
                    {(["x", "y", "width", "height"] as const).map((key) => (
                      <label key={key} className="text-xs">
                        {key} (%)
                        <CanvasInput
                          aria-label={`Image region ${key}`}
                          type="number"
                          min="0"
                          max="100"
                          step="0.1"
                          value={Number((region?.[key] ?? 0).toFixed(2))}
                          onChange={(event) => {
                            remember();
                            const number = Math.max(0, Math.min(100, Number(event.target.value)));
                            setSelection((value) => {
                              const selectedRegion =
                                action === "annotate"
                                  ? value.annotations.find(
                                      (note) => note.id === value.activeAnnotation,
                                    )?.region
                                  : value.region;
                              const next = {
                                ...(selectedRegion ?? { x: 0, y: 0, width: 0, height: 0 }),
                                [key]: number,
                              };
                              next.width = Math.min(next.width, 100 - next.x);
                              next.height = Math.min(next.height, 100 - next.y);
                              return action === "annotate"
                                ? {
                                    ...value,
                                    annotations: value.annotations.map((note) =>
                                      note.id === value.activeAnnotation
                                        ? { ...note, region: next }
                                        : note,
                                    ),
                                  }
                                : { ...value, region: next };
                            });
                          }}
                          className="mt-1 h-8 w-full rounded-md border border-input bg-background px-2"
                        />
                      </label>
                    ))}
                  </div>
                </details>
              )}
              {operation !== "crop" && (
                <details
                  open={unavailable || undefined}
                  className="rounded-lg border border-border p-3"
                >
                  <CanvasSummary>
                    <SlidersHorizontal className="mr-2 inline size-3.5" />
                    Model settings
                  </CanvasSummary>
                  <div className="mt-3 space-y-2">
                    <CanvasSelect
                      id="canvas-image-edit-model"
                      aria-label="Image edit model"
                      portalContainer={root}
                      value={modelKey}
                      disabled={busy || models.isPending || models.isError}
                      onValueChange={setModelKey}
                      options={choices.map((choice) => ({
                        value: choice.key,
                        label: `${choice.key || "Default model"}${supports(choice) ? "" : " (unsupported for this edit)"}`,
                        disabled: !supports(choice),
                      }))}
                    />
                    {selectedModel && (
                      <p className="break-words text-xs text-muted-foreground">
                        {selectedModel.model} · {selectedModel.provider}
                      </p>
                    )}
                  </div>
                </details>
              )}
              {unavailable && !models.isPending && (
                <p
                  role="status"
                  className="mt-3 text-xs leading-relaxed text-amber-700 dark:text-amber-400"
                >
                  {choices.some(supports)
                    ? "Choose a configured model that supports this tool in Model settings."
                    : "No configured model supports this tool. Choose another tool or add a compatible model to your configuration."}
                </p>
              )}
            </>
          )}
          {createdId && (
            <div className="space-y-3">
              <p role="status" className="text-xs text-muted-foreground">
                {editingRun
                  ? "Generating through Chat. Follow progress and approvals in the conversation."
                  : result
                    ? "Your edited image is ready."
                    : progress.error || "Waiting for the result from Chat…"}
              </p>
              {editingRun && (
                <Button
                  type="button"
                  size="sm"
                  variant="outline"
                  onClick={() => void runner.cancel(createdId)}
                >
                  Stop this edit
                </Button>
              )}
              {!editingRun && !result && progress.error && (
                <Button
                  type="button"
                  size="sm"
                  variant="outline"
                  onClick={() =>
                    void runner.run([createdId]).catch((failure) => setError(errorMessage(failure)))
                  }
                >
                  Retry this edit
                </Button>
              )}
              {versions.length > 0 && (
                <CanvasSelect
                  aria-label="Review edit version"
                  portalContainer={root}
                  value={reviewed?.id ?? ""}
                  options={versions.map((version, index) => ({
                    value: version.id,
                    label: `Version ${index + 1}`,
                  }))}
                  onValueChange={setReviewId}
                />
              )}
              {result && (
                <>
                  <Button
                    type="button"
                    size="sm"
                    variant="outline"
                    className="w-full"
                    aria-pressed={compare}
                    onClick={() => setCompare(!compare)}
                  >
                    {compare ? "Show result" : "Compare original"}
                  </Button>
                  {onContinue && (
                    <Button
                      type="button"
                      size="sm"
                      className="w-full"
                      disabled={progress.running}
                      onClick={() => onContinue(result, createdId)}
                    >
                      Continue editing
                    </Button>
                  )}
                </>
              )}
            </div>
          )}
        </aside>
      </div>
      <footer className="shrink-0 border-t border-border bg-card p-3">
        {content.isPending && (
          <p role="status" className="mb-2 text-xs">
            Loading original image…
          </p>
        )}
        {models.isError && (
          <p role="alert" className="mb-2 text-xs text-destructive">
            Could not load configured edit models.{" "}
            <Button
              variant="link"
              type="button"
              className="h-auto whitespace-normal p-0 text-xs underline"
              onClick={() => void models.refetch()}
            >
              Retry
            </Button>
          </p>
        )}
        {(error || content.isError || resultContent.isError) && (
          <p role="alert" className="mb-2 text-xs text-destructive">
            {error ||
              (content.isError
                ? `Could not capture the original image: ${errorMessage(content.error)}`
                : "Could not load the edited image. Reopen the editor to retry.")}
          </p>
        )}
        {!createdId ? (
          <div className="flex items-end gap-3">
            {operation !== "crop" && (
              <Textarea
                aria-label="Image edit direction"
                disabled={busy}
                value={direction}
                onChange={(event) => setDirection(event.target.value)}
                maxLength={20000}
                placeholder={
                  action === "annotate"
                    ? "Common direction for all annotations (optional)…"
                    : action === "erase"
                      ? "Optional: describe how the area should look after removal…"
                      : action === "inpaint"
                        ? "Describe what you want in the selected area…"
                        : "Optional: describe your edit…"
                }
                className="h-20 min-w-0 flex-1 resize-none rounded-xl border border-input bg-background px-3 py-2 text-sm outline-none focus-visible:ring-2 focus-visible:ring-ring"
              />
            )}
            <div className={cn("shrink-0", operation === "crop" && "ml-auto")}>
              <Button
                type="button"
                disabled={!!invalid}
                onClick={() => void apply()}
                className="h-10 gap-2 rounded-xl px-5"
              >
                {busy ? (
                  <Loader2 className="size-4 animate-spin" />
                ) : (
                  <Sparkles className="size-4" />
                )}
                {busy
                  ? "Preparing…"
                  : operation === "crop"
                    ? "Save cropped version"
                    : "Generate edit"}
              </Button>
              <p className="mt-1.5 text-center text-[11px] text-muted-foreground">
                {operation === "crop" ? "Saves a new PNG copy" : "Via Chat · original preserved"}
              </p>
            </div>
          </div>
        ) : (
          <div className="flex items-center justify-between gap-3 text-xs text-muted-foreground">
            <span className="flex items-center gap-2">
              {editingRun && <Loader2 className="size-3.5 animate-spin" />}
              {editingRun
                ? "Chat is working on your edit"
                : "Source and results saved on the canvas"}
            </span>
            <Button type="button" size="sm" variant="outline" onClick={onClose}>
              Back to canvas
            </Button>
          </div>
        )}
      </footer>
    </section>
  );
}
