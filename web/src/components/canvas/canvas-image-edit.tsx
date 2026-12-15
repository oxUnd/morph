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
} from "lucide-react";
import { useEffect, useRef, useState, useSyncExternalStore } from "react";
import { Button } from "@/components/ui/button";
import { CloseButton } from "@/components/ui/close-button";
import { Input } from "@/components/ui/input";
import { Textarea } from "@/components/ui/textarea";
import { useSessionStreams } from "@/hooks/use-session-stream";
import { msg, quantity, useMessages, valueLabel } from "@/i18n";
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
import { CanvasSummary } from "./canvas-fields";
import { CanvasSelect } from "./canvas-select";
import { ImageEditorStage } from "./image-editor-stage";

type EditAction = "inpaint" | "erase" | "crop" | "expand" | "remove_background" | "annotate";
const tools = [
  {
    id: "inpaint",
    get label() {
      return msg("common.editArea");
    },
    icon: Sparkles,
  },
  {
    id: "annotate",
    get label() {
      return msg("common.annotations");
    },
    icon: MessageSquarePlus,
  },
  {
    id: "erase",
    get label() {
      return msg("common.removeObject");
    },
    icon: Eraser,
  },
  {
    id: "crop",
    get label() {
      return msg("common.crop");
    },
    icon: CropIcon,
  },
  {
    id: "expand",
    get label() {
      return msg("common.expand");
    },
    icon: Expand,
  },
  {
    id: "remove_background",
    get label() {
      return msg("common.background");
    },
    icon: ImageMinus,
  },
] as const;

async function sourceDigest(blob: Blob): Promise<string> {
  if (blob.size > 64 * 1024 * 1024)
    throw new Error(msg("canvas.imageEditingSupportsSourceFilesUpTo64"));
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
  const t = useMessages();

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
    root.querySelector<HTMLButtonElement>("[data-close-editor]")?.focus();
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
      throw new Error(t("canvas.brushMasksSupportSourceImagesUpTo32"));
    const canvas = document.createElement("canvas");
    canvas.width = original.naturalWidth;
    canvas.height = original.naturalHeight;
    const context = canvas.getContext("2d");
    if (!context) throw new Error(t("canvas.maskDrawingIsUnavailable"));
    paintImageMask(context, dimensions, selection.strokes);
    if (
      !context
        .getImageData(0, 0, canvas.width, canvas.height)
        .data.some((value, index) => index % 4 === 3 && value < 128)
    )
      throw new Error(t("canvas.paintAnAreaToEditBeforeGenerating"));
    const blob = await new Promise<Blob>((resolve, reject) =>
      canvas.toBlob(
        (value) => (value ? resolve(value) : reject(new Error(t("canvas.maskExportFailed")))),
        "image/png",
      ),
    );
    return new File([blob], captureName(source.file.name, "mask"), { type: "image/png" });
  }
  async function expansionFiles(): Promise<[File, File]> {
    const original = image.current;
    if (!original) throw new Error(t("canvas.loadTheSourceImageFirst"));
    const { width, height, x, y } = expansionSize(dimensions, selection.padding);
    if (width * height > 32_000_000)
      throw new Error(t("canvas.expandedImagesAreLimitedTo32MegapixelsResize"));
    const result: File[] = [];
    for (const mask of [false, true]) {
      const canvas = document.createElement("canvas");
      canvas.width = width;
      canvas.height = height;
      const context = canvas.getContext("2d");
      if (!context) throw new Error(t("canvas.imageExpansionIsUnavailable"));
      if (mask) {
        context.fillStyle = "white";
        context.fillRect(x, y, original.naturalWidth, original.naturalHeight);
      } else context.drawImage(original, x, y);
      const blob = await new Promise<Blob>((resolve, reject) =>
        canvas.toBlob(
          (value) =>
            value ? resolve(value) : reject(new Error(t("canvas.expansionPreparationFailed"))),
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
        throw new Error(t("canvas.stopTheCurrentWorkflowBeforePreparingAnotherImage"));
      if (store.getSnapshot().role !== "owner")
        throw new Error(t("canvas.onlyTheOwnerCanCreateEditedResults"));
      if (operation !== "crop" && unavailable)
        throw new Error(t("canvas.chooseAConfiguredModelThatSupportsThisEdit"));
      if (action === "inpaint" && !direction.trim())
        throw new Error(t("canvas.describeTheChangeInsideTheSelectedArea"));
      const region = selection.region ?? fullCrop;
      if (
        action === "annotate" &&
        (!selection.annotations.length ||
          selection.annotations.length > 8 ||
          selection.annotations.some(
            (note) => !note.label.trim() || note.region.width < 0.001 || note.region.height < 0.001,
          ))
      )
        throw new Error(t("canvas.addUpToEightRegionsAndDescribeThe"));
      if (
        ((operation === "inpaint" && mode === "rectangle" && action !== "annotate") ||
          operation === "crop") &&
        (!selection.region || region.width <= 0 || region.height <= 0)
      )
        throw new Error(t("canvas.drawAnAreaOnTheImageFirst"));
      if (
        operation === "expand" &&
        expansionSize(dimensions, selection.padding).width *
          expansionSize(dimensions, selection.padding).height <=
          dimensions.width * dimensions.height
      )
        throw new Error(t("canvas.dragAnEdgeOutwardToAddSpace"));
      const snapshot = store.getSnapshot().document;
      const retained = snapshot.items.find((item) => item.id === source.id);
      if (
        retained?.kind !== "file" ||
        JSON.stringify(retained.file) !== JSON.stringify(source.file)
      )
        throw new Error(t("canvas.theSelectedSourceFileChangedOrWasRemoved"));
      let input = snapshot;
      let sourceSha256 = content.data.sha256;
      const references = [source.id];
      if (guideOverflow) throw new Error(t("canvas.removeExcessReferenceImagesOrChangeModel"));
      if (canGuide) {
        for (const id of guides) {
          const guide = snapshot.items.find((item) => item.id === id);
          if (guide?.kind !== "file" || !guide.file.mime.startsWith("image/"))
            throw new Error(t("canvas.aReferenceImageIsUnavailableReopenTheEditor"));
          references.push(id);
        }
      }
      let maskId: string | undefined;
      if (operation === "inpaint" && mode === "brush" && action !== "annotate") {
        if (!selection.strokes.some((stroke) => !stroke.erase && stroke.points.length))
          throw new Error(t("canvas.paintTheAreaToEditFirst"));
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
          title: t("common.editMask"),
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
                title: index ? t("canvas.expansionMask") : t("canvas.expandedSource"),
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
        throw new Error(t("canvas.describeTheChangeInsideTheSelectedArea"));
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
            if (!edge) throw new Error(t("canvas.aSelectedImageIsNoLongerOnThe"));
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
          throw new Error(t("canvas.selectALargerCropRegion"));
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
        throw new Error(t("canvas.theSelectedSourceFileChangedWhilePreparingThe"));
      const merged = mergeCanvas(snapshot, updated, latest);
      if (merged.conflicts.length)
        throw new Error(t("canvas.theSourceChangedWhilePreparingTheEditReopen"));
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
            {t("common.editImage")}
          </h2>
          <p className="truncate text-xs text-muted-foreground" title={source.file.name}>
            {source.file.name}
            {sourceOrdinal > 0 ? ` · Version ${sourceOrdinal}` : ""} · {dimensions.width} ×{" "}
            {dimensions.height}
          </p>
        </div>
        <Button
          type="button"
          size="icon-sm"
          variant="ghost"
          aria-label={t("canvas.undoImageSelection")}
          disabled={!past.length || busy || !!createdId}
          onClick={undo}
        >
          <Undo2 className="size-4" />
        </Button>
        <Button
          type="button"
          size="icon-sm"
          variant="ghost"
          aria-label={t("canvas.redoImageSelection")}
          disabled={!future.length || busy || !!createdId}
          onClick={redo}
        >
          <Redo2 className="size-4" />
        </Button>
        <CloseButton
          data-close-editor=""
          aria-label={t("canvas.closeImageEditor")}
          disabled={busy}
          onClick={onClose}
        />
      </header>
      <div
        role="toolbar"
        aria-label={t("canvas.imageEditingTools")}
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
          onError={() => setError(t("canvas.thisImageCouldNotBeLoadedForEditing"))}
          resultUrl={resultUrl}
          compare={compare}
          locate={action === "annotate" ? locate : undefined}
        />
        <aside
          aria-label={t("canvas.imageEditSettings")}
          className="max-h-[42%] shrink-0 overflow-y-auto border-t border-border bg-card p-4 @min-[700px]/editor:max-h-none @min-[700px]/editor:w-72 @min-[700px]/editor:border-l @min-[700px]/editor:border-t-0"
        >
          <div className="mb-4">
            <h3 className="text-sm font-medium">
              {createdId
                ? t("canvas.reviewYourEdit")
                : tools.find((tool) => tool.id === action)?.label}
            </h3>
            <p className="mt-1 text-xs leading-relaxed text-muted-foreground">
              {createdId
                ? t("canvas.yourSourceStaysUnchangedResultsAreRetainedOn")
                : action === "annotate"
                  ? t("canvas.drawABoxOrClickToAddA")
                  : action === "crop"
                    ? t("canvas.frameTheImageDragTheCornersOrChoose")
                    : action === "expand"
                      ? t("canvas.dragAnOuterEdgeToCreateSpaceFor")
                      : action === "remove_background"
                        ? t("canvas.keepTheSubjectAndCreateATransparentBackground")
                        : t("canvas.selectWhatToChangeEverythingOutsideYourSelection")}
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
                    className="w-full"
                    disabled={busy || selection.annotations.length >= 8}
                    onClick={addAnnotation}
                  >
                    <Plus className="size-4" />
                    {t("canvas.addAnnotation")}{" "}
                    <span className="ml-auto tabular-nums text-muted-foreground">
                      {selection.annotations.length}/8
                    </span>
                  </Button>
                  {!selection.annotations.length && (
                    <p className="rounded-lg border border-dashed border-border p-3 text-xs leading-relaxed text-muted-foreground">
                      {t("canvas.markAnAreaOnTheImageThenDescribe")}
                    </p>
                  )}
                  <ol aria-label={t("canvas.imageAnnotations")} className="space-y-3">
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
                            aria-label={t("canvas.locateAnnotation", { 0: index + 1 })}
                            onClick={() => selectAnnotation(note, true)}
                            className="flex h-auto min-w-0 flex-1 px-0 py-0 items-center gap-2 rounded-md text-left text-xs font-medium outline-none focus-visible:ring-2 focus-visible:ring-ring"
                          >
                            <span className="flex size-6 shrink-0 items-center justify-center rounded-full bg-primary text-primary-foreground">
                              {index + 1}
                            </span>
                            {t("common.region")} {index + 1}
                            <MapPin className="ml-auto size-3.5 text-muted-foreground" />
                          </Button>
                          <Button
                            type="button"
                            size="icon-compact"
                            variant="ghost"
                            aria-label={t("canvas.removeAnnotation", { 0: index + 1 })}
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
                          aria-label={t("canvas.instructionForAnnotation", { 0: index + 1 })}
                          disabled={busy}
                          maxLength={2000}
                          value={note.label}
                          placeholder={t("canvas.whatShouldChangeInThisArea")}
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
                          className="h-20 text-xs leading-relaxed"
                        />
                      </li>
                    ))}
                  </ol>
                  {overlaps.length > 0 && (
                    <p role="status" className="text-xs leading-relaxed text-warning">
                      {t("common.regions")} {overlaps.join(", ")}{" "}
                      {t("canvas.overlapTheirInstructionsWillBeInterpretedTogetherSeparate")}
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
                          tool === "rectangle"
                            ? t("canvas.rectangleSelection")
                            : t("canvas.brushSelection")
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
                        {tool === "rectangle" ? t("common.rectangle") : t("common.brush")}
                      </Button>
                    ))}
                  </div>
                  {mode === "brush" && (
                    <>
                      <label className="block text-xs">
                        {t("common.brushSize")}{" "}
                        <span className="float-right tabular-nums text-muted-foreground">
                          {Math.round((dimensions.width * brushSize) / 100)} px
                        </span>
                        <Input
                          density="compact"
                          type="range"
                          aria-label={t("common.brushSize")}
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
                          {t("common.add")}
                        </Button>
                        <Button
                          type="button"
                          size="sm"
                          variant={erasing ? "secondary" : "outline"}
                          aria-pressed={erasing}
                          onClick={() => setErasing(true)}
                        >
                          <Eraser className="size-3" />
                          {t("common.subtract")}
                        </Button>
                      </div>
                      <label className="flex items-center gap-2 text-xs">
                        <Input
                          density="compact"
                          type="checkbox"
                          checked={showMask}
                          onChange={(event) => setShowMask(event.target.checked)}
                        />
                        {t("canvas.showSelection")}
                      </label>
                    </>
                  )}
                </div>
              )}
              {action === "crop" && (
                <div className="mb-4 block space-y-2 text-xs">
                  <label htmlFor="image-editor-crop-ratio">{t("common.aspectRatio")}</label>
                  <CanvasSelect
                    id="image-editor-crop-ratio"
                    aria-label={t("canvas.cropAspectRatio")}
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
                    {t("common.output")} {Math.round(cropWidth * cropScale)} ×{" "}
                    {Math.round(cropHeight * cropScale)} px · PNG
                    {cropScale < 1 ? " · limited to 4096 px" : ""}
                  </span>
                </div>
              )}
              {action === "expand" && (
                <div className="mb-4 space-y-3">
                  <CanvasSelect
                    aria-label={t("canvas.expansionAspectRatio")}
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
                        {valueLabel(side)} (%)
                        <Input
                          density="compact"
                          aria-label={t("canvas.expansion", { 0: valueLabel(side) })}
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
                          className="mt-1"
                        />
                      </label>
                    ))}
                  </div>
                  <p className="text-xs text-muted-foreground">
                    {t("common.output")} {expanded.width} × {expanded.height} px
                  </p>
                </div>
              )}
              {guideOverflow && (
                <p role="alert" className="mb-2 text-xs text-destructive">
                  {quantity("canvas.extraImages", guides.length - guideLimit)}
                </p>
              )}
              {canGuide && guideOptions.length > 0 && (
                <details className="mb-4 rounded-lg border border-border p-3 text-xs">
                  <CanvasSummary>
                    {t("canvas.referenceImages")} {guides.length}/{guideLimit}
                  </CanvasSummary>
                  <p className="my-2 text-muted-foreground">
                    {t("canvas.editImage1")}
                    {source.file.name}
                    {t("canvas.mentionImage2AndLaterReferencesInYour")}
                  </p>
                  <div className="max-h-40 space-y-1 overflow-auto">
                    {guideOptions.map(({ id, file }) => {
                      const index = guides.indexOf(id);
                      return (
                        <label key={id} className="flex min-h-7 items-center gap-2">
                          <Input
                            density="compact"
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
                  {t("canvas.clearSelection")}
                </Button>
              )}
              {selecting && (mode !== "brush" || action === "crop") && (
                <details className="mb-4 rounded-lg border border-border p-3">
                  <CanvasSummary>{t("canvas.preciseSelection")}</CanvasSummary>
                  <div className="mt-3 grid grid-cols-2 gap-2">
                    {(["x", "y", "width", "height"] as const).map((key) => (
                      <label key={key} className="text-xs">
                        {key} (%)
                        <Input
                          density="compact"
                          aria-label={t("canvas.imageRegion", { 0: key })}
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
                          className="mt-1"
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
                    {t("canvas.modelSettings")}
                  </CanvasSummary>
                  <div className="mt-3 space-y-2">
                    <CanvasSelect
                      id="canvas-image-edit-model"
                      aria-label={t("canvas.imageEditModel")}
                      portalContainer={root}
                      value={modelKey}
                      disabled={busy || models.isPending || models.isError}
                      onValueChange={setModelKey}
                      options={choices.map((choice) => ({
                        value: choice.key,
                        label: `${choice.key || t("common.defaultModel")}${supports(choice) ? "" : t("canvas.unsupportedEdit")}`,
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
                <p role="status" className="mt-3 text-xs leading-relaxed text-warning">
                  {choices.some(supports)
                    ? t("canvas.chooseAConfiguredModelThatSupportsThisTool")
                    : t("canvas.noConfiguredModelSupportsThisToolChooseAnother")}
                </p>
              )}
            </>
          )}
          {createdId && (
            <div className="space-y-3">
              <p role="status" className="text-xs text-muted-foreground">
                {editingRun
                  ? t("canvas.generatingThroughChatFollowProgressAndApprovalsIn")
                  : result
                    ? t("canvas.yourEditedImageIsReady")
                    : progress.error || t("canvas.waitingForTheResultFromChat")}
              </p>
              {editingRun && (
                <Button
                  type="button"
                  size="sm"
                  variant="outline"
                  onClick={() => void runner.cancel(createdId)}
                >
                  {t("canvas.stopThisEdit")}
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
                  {t("canvas.retryThisEdit")}
                </Button>
              )}
              {versions.length > 0 && (
                <CanvasSelect
                  aria-label={t("canvas.reviewEditVersion")}
                  portalContainer={root}
                  value={reviewed?.id ?? ""}
                  options={versions.map((version, index) => ({
                    value: version.id,
                    label: t("common.version", { 0: index + 1 }),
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
                    {compare ? t("common.showResult") : t("canvas.compareOriginal")}
                  </Button>
                  {onContinue && (
                    <Button
                      type="button"
                      size="sm"
                      className="w-full"
                      disabled={progress.running}
                      onClick={() => onContinue(result, createdId)}
                    >
                      {t("canvas.continueEditing")}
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
            {t("canvas.loadingOriginalImage")}
          </p>
        )}
        {models.isError && (
          <p role="alert" className="mb-2 text-xs text-destructive">
            {t("canvas.couldNotLoadConfiguredEditModels")}{" "}
            <Button
              variant="link"
              type="button"
              className="h-auto whitespace-normal p-0 text-xs underline"
              onClick={() => void models.refetch()}
            >
              {t("common.retry")}
            </Button>
          </p>
        )}
        {(error || content.isError || resultContent.isError) && (
          <p role="alert" className="mb-2 text-xs text-destructive">
            {error ||
              (content.isError
                ? t("canvas.couldNotCaptureTheOriginalImage", { 0: errorMessage(content.error) })
                : t("canvas.couldNotLoadTheEditedImageReopenThe"))}
          </p>
        )}
        {!createdId ? (
          <div className="flex items-end gap-3">
            {operation !== "crop" && (
              <Textarea
                aria-label={t("canvas.imageEditDirection")}
                disabled={busy}
                value={direction}
                onChange={(event) => setDirection(event.target.value)}
                maxLength={20000}
                placeholder={
                  action === "annotate"
                    ? t("canvas.commonDirectionForAllAnnotationsOptional")
                    : action === "erase"
                      ? t("canvas.optionalDescribeHowTheAreaShouldLookAfter")
                      : action === "inpaint"
                        ? t("canvas.describeWhatYouWantInTheSelectedArea")
                        : t("canvas.optionalDescribeYourEdit")
                }
                className="h-20 flex-1"
              />
            )}
            <div className={cn("shrink-0", operation === "crop" && "ml-auto")}>
              <Button type="button" disabled={!!invalid} onClick={() => void apply()} size="lg">
                {busy ? (
                  <Loader2 className="size-4 animate-spin" />
                ) : (
                  <Sparkles className="size-4" />
                )}
                {busy
                  ? t("common.preparing")
                  : operation === "crop"
                    ? t("canvas.saveCroppedVersion")
                    : t("common.generateEdit")}
              </Button>
              <p className="mt-1.5 text-center text-caption text-muted-foreground">
                {operation === "crop"
                  ? t("canvas.savesANewPNGCopy")
                  : t("canvas.viaChatOriginalPreserved")}
              </p>
            </div>
          </div>
        ) : (
          <div className="flex items-center justify-between gap-3 text-xs text-muted-foreground">
            <span className="flex items-center gap-2">
              {editingRun && <Loader2 className="size-3.5 animate-spin" />}
              {editingRun
                ? t("canvas.chatIsWorkingOnYourEdit")
                : t("canvas.sourceAndResultsSavedOnTheCanvas")}
            </span>
            <Button type="button" size="sm" variant="outline" onClick={onClose}>
              {t("canvas.backToCanvas")}
            </Button>
          </div>
        )}
      </footer>
    </section>
  );
}
