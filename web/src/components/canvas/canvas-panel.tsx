import { useQuery, useQueryClient } from "@tanstack/react-query";
import {
  Check,
  Clapperboard,
  Copy,
  Loader2,
  MessageCirclePlus,
  PanelsTopLeft,
  Pencil,
  Redo2,
  SlidersHorizontal,
  Sparkles,
  Undo2,
  Users,
  X,
} from "lucide-react";
import {
  type ChangeEvent,
  type ReactNode,
  useCallback,
  useEffect,
  useMemo,
  useRef,
  useState,
  useSyncExternalStore,
} from "react";
import { FileThumbnail } from "@/components/files/file-thumbnail";
import { Button } from "@/components/ui/button";
import { CloseButton } from "@/components/ui/close-button";
import { Input } from "@/components/ui/input";
import { Notice } from "@/components/ui/notice";
import { PanelHeader, PanelTitle } from "@/components/ui/panel-header";
import { useCanvasPresence } from "@/hooks/use-canvas-presence";
import { useFilePages } from "@/hooks/use-file-pages";
import { useSessionStreams } from "@/hooks/use-session-stream";
import { useMessages } from "@/i18n";
import { api, errorMessage } from "@/lib/api";
import {
  CANVAS_LIMIT,
  type CanvasItem,
  canvasObjectCount,
  type Point,
  toCanvas,
} from "@/lib/canvas";
import { duplicateCanvasItems } from "@/lib/canvas-commands";
import { useCanvas } from "@/lib/canvas-context";
import {
  type CanvasFileItem,
  type CanvasGeneration,
  canvasBoardItems,
  canvasReferenceCard,
  currentVersion,
  versionFile,
} from "@/lib/canvas-creative";
import { type CutRequest, cutMedia, isCut, mediaType } from "@/lib/canvas-cut";
import {
  type CanvasExportFormat,
  type CanvasExportOptions,
  downloadCanvas,
  exportCanvas,
} from "@/lib/canvas-export";
import { canvasBranchIds } from "@/lib/canvas-graph";
import { tidyCanvas } from "@/lib/canvas-layout";
import { canvasPackage } from "@/lib/canvas-package";
import type { CanvasStore } from "@/lib/canvas-store";
import { canLinkSelection, createBesideSelection } from "@/lib/canvas-wiring";
import { blockedCanvasSteps } from "@/lib/canvas-workflow";
import { fileKey, isHtmlFile, type ManagedFile } from "@/lib/files";
import { assetLimit, UploadCancelled, videoLimit } from "@/lib/upload-queue";
import { cn } from "@/lib/utils";
import { CanvasCollaboration } from "./canvas-collaboration";
import { CanvasCreation, CanvasFinals } from "./canvas-creation";
import { CanvasCut, OpenCut } from "./canvas-cut";
import { CanvasDepth } from "./canvas-depth";
import { hasGenerationSheet } from "./canvas-generation-sheet";
import { CanvasHtmlPicker } from "./canvas-html-picker";
import { CanvasImageEdit } from "./canvas-image-edit";
import { CanvasProjectHistory } from "./canvas-library";
import { CanvasMenu } from "./canvas-menu";
import { CanvasNavigator } from "./canvas-navigator";
import { CanvasQuickTools, CanvasReferenceMenu } from "./canvas-quick-tools";
import { CanvasRename } from "./canvas-rename";
import { CanvasBoardMenu, CanvasSelectionMenu, CanvasStudio } from "./canvas-studio";
import { type CanvasFocusRequest, CanvasViewport } from "./canvas-viewport";
import { CanvasWorkflowNotice } from "./canvas-workflow-notice";
import { CanvasRunControls, CanvasWorkflowPanel } from "./canvas-workflow-panel";

function CanvasNotifications({
  store,
  onLocate,
  children,
}: {
  store: CanvasStore;
  onLocate: (id: string) => void;
  children: ReactNode;
}) {
  const t = useMessages();
  // Reserve the workflow column first. Equal side columns center other notices
  // while there is room, then the left column gives way to the workflow.
  const surface =
    "pointer-events-auto max-h-full min-h-0 min-w-0 overflow-y-auto overscroll-contain rounded-xl border border-border/80 bg-card/95 text-card-foreground shadow-md backdrop-blur-md empty:hidden";
  return (
    <section
      aria-label={t("canvas.canvasNotifications")}
      className="pointer-events-none absolute inset-x-3 top-2 z-40 grid h-[40%] grid-cols-1 content-start items-start justify-items-center gap-2 [overflow-wrap:anywhere] @min-[760px]/board:grid-cols-[minmax(0,1fr)_fit-content(36rem)_minmax(max-content,1fr)]"
    >
      <div
        className={cn(
          surface,
          "w-fit max-w-[min(100%,20rem)] @min-[760px]/board:col-start-3 @min-[760px]/board:row-start-1 @min-[760px]/board:justify-self-end",
        )}
      >
        <CanvasWorkflowNotice store={store} onLocate={onLocate} />
      </div>
      <div
        className={cn(
          surface,
          "w-fit max-w-[min(100%,36rem)] divide-y divide-border @min-[760px]/board:col-start-2 @min-[760px]/board:row-start-1 @min-[760px]/board:w-auto @min-[760px]/board:max-w-xl @min-[760px]/board:justify-self-stretch",
        )}
      >
        {children}
      </div>
    </section>
  );
}

function CanvasFiles({
  sessionId,
  enabled,
  items,
  onAdd,
  onClose,
}: {
  sessionId: string;
  enabled: boolean;
  items: CanvasItem[];
  onAdd: (files: ManagedFile[]) => Promise<void>;
  onClose: () => void;
}) {
  const t = useMessages();

  const query = useFilePages(sessionId, "session", "workspace", "", enabled);
  const existing = new Set(
    items.flatMap((item) => (item.kind === "file" ? [fileKey(item.file)] : [])),
  );
  return (
    <section
      aria-label={t("canvas.canvasSessionFiles")}
      className="flex h-48 shrink-0 flex-col border-t border-border bg-card"
    >
      <header className="flex items-center gap-2 px-4 py-2 text-xs">
        <h3 className="flex-1 font-medium">{t("canvas.filesFromThisConversation")}</h3>
        <Button
          size="xs"
          variant="ghost"
          disabled={query.isFetching}
          onClick={() => void query.refresh()}
        >
          {t("common.refresh")}
        </Button>
        <CloseButton size="icon-xs" aria-label={t("canvas.closeSessionFiles")} onClick={onClose} />
      </header>
      <div className="flex flex-1 items-start gap-3 overflow-x-auto px-4 pb-3">
        {query.entries.map((file) => (
          <button
            key={fileKey(file)}
            type="button"
            aria-label={t("canvas.addToCanvas", { 0: file.name })}
            className="relative w-28 shrink-0 rounded-lg text-left"
            onClick={() => void onAdd([file])}
          >
            <FileThumbnail
              sessionId={sessionId}
              file={file}
              className="h-20 w-28 rounded-md border border-border"
            />
            {existing.has(fileKey(file)) && (
              <Check
                className="absolute right-1 top-1 size-4 rounded-full bg-primary p-0.5 text-primary-foreground"
                aria-label={t("canvas.alreadyOnCanvas")}
              />
            )}
            <span className="mt-1.5 block truncate text-xs" title={file.name}>
              {file.name}
            </span>
          </button>
        ))}
        {query.isPending && (
          <p role="status" className="py-4 text-xs text-muted-foreground">
            {t("canvas.loadingSessionFiles")}
          </p>
        )}
        {query.error && (
          <div role="alert" className="py-4 text-xs text-destructive">
            {t("canvas.couldNotLoadFiles")} {errorMessage(query.error)}{" "}
            <Button size="xs" variant="ghost" onClick={() => void query.refresh()}>
              {t("common.retry")}
            </Button>
          </div>
        )}
        {query.isSuccess && !query.entries.length && (
          <p className="py-4 text-xs text-muted-foreground">
            {query.hasMore
              ? t("canvas.noFilesInThisBatchLoadMoreTo")
              : t("canvas.uploadedReferencesAndGeneratedResultsWillAppearHere")}
          </p>
        )}
        {query.hasMore && (
          <Button
            size="xs"
            variant="outline"
            disabled={query.isFetchingNextPage}
            onClick={() => void query.loadMore()}
          >
            {t("common.loadMore")}
          </Button>
        )}
      </div>
    </section>
  );
}

export function CanvasPanel({
  sessionId,
  store,
  state,
  visible,
  selected,
  onSelect,
  creating,
  onCreatingChange,
  referenceFocus,
  onAddFiles,
  onClose,
  onUse,
  error,
  onError,
}: {
  sessionId: string;
  store: CanvasStore;
  state: ReturnType<CanvasStore["getSnapshot"]>;
  visible: boolean;
  selected: string[];
  onSelect: (ids: string[]) => void;
  creating: boolean;
  onCreatingChange: (creating: boolean) => void;
  referenceFocus?: { id?: string; template?: string; version: number };
  onAddFiles: (files: ManagedFile[], point?: Point) => Promise<void>;
  onClose: () => void;
  onUse: (items: CanvasItem[]) => void;
  error: string;
  onError: (error: string) => void;
}) {
  const t = useMessages();

  const client = useQueryClient();
  const catalog = useQuery({
    queryKey: ["canvas-models", sessionId],
    queryFn: () => api.canvasModels(sessionId),
    enabled: visible && state.serverRuns && state.role === "owner",
    staleTime: 60_000,
    retry: false,
  }).data?.model_catalog;
  const stream = useSessionStreams().get(sessionId);
  const runner = stream.canvasWorkflow;
  const run = useSyncExternalStore(runner.subscribe, runner.getSnapshot);
  const [starterDismissed, setStarterDismissed] = useState(false);
  const [creationType, setCreationType] = useState<CanvasGeneration["modality"]>();
  const creationInput = useRef<HTMLTextAreaElement>(null);
  const [creationFocus, requestCreationFocus] = useState(0);
  useEffect(() => {
    if (creationFocus) creationInput.current?.focus();
  }, [creationFocus]);
  function openCreation(type?: CanvasGeneration["modality"]) {
    setCreationType(type);
    startCreation();
    requestCreationFocus((value) => value + 1);
  }
  function startCreation() {
    if (!creating) onCreatingChange(true);
  }
  function closeCreation() {
    setCreationType(undefined);
    onCreatingChange(false);
    setStarterDismissed(true);
  }
  const [focusRequest, setFocusRequest] = useState<CanvasFocusRequest>();
  const [branchSeeds, setBranchSeeds] = useState<string[] | null>(null);
  const revealedReference = useRef(0);
  useEffect(() => {
    if (!referenceFocus || !state.ready || revealedReference.current === referenceFocus.version)
      return;
    revealedReference.current = referenceFocus.version;
    setBranchSeeds(null);
    if (referenceFocus.id) {
      if (!state.document.items.some((item) => item.id === referenceFocus.id)) {
        onError(t("canvas.thisReferencedCardIsNoLongerAvailable"));
        return;
      }
      const id = canvasReferenceCard(state.document, referenceFocus.id)?.id ?? referenceFocus.id;
      onSelect([id]);
      setFocusRequest({ id });
    } else {
      onSelect([]);
      setFit((value) => value + 1);
    }
  }, [referenceFocus, state.ready, state.document, onError, onSelect, t]);
  const [gallery, setGallery] = useState(false);
  const [htmlPicker, setHtmlPicker] = useState(false);
  const [minimap, setMinimap] = useState(false);
  const exportLayout = useRef<CanvasItem[]>([]);
  const onLayout = useCallback((items: CanvasItem[]) => {
    exportLayout.current = items;
  }, []);
  const [exporting, setExporting] = useState(false);
  const [arranging, setArranging] = useState(false);
  const [cut, setCut] = useState<CutRequest>();
  const cutTrigger = useRef<HTMLElement | null>(null);
  useEffect(() => {
    if (cut || !cutTrigger.current) return;
    const trigger = cutTrigger.current;
    cutTrigger.current = null;
    if (visible && trigger.isConnected) trigger.focus({ preventScroll: true });
  }, [cut, visible]);
  const [editingImage, setEditingImage] = useState<{
    source: CanvasFileItem;
    referenceId: string;
  } | null>(null);
  const canvas = useCanvas();
  const shared = canvas?.shared;
  const readonly = state.role === "viewer" || !state.ready;
  const presence = useCanvasPresence(
    sessionId,
    visible && state.ready && state.serverRuns,
    selected,
    state.live,
    state.operations,
  );
  const [fit, setFit] = useState(0);
  const [uploading, setUploading] = useState(false);
  const uploadLock = useRef(false);
  const [failedUploads, setFailedUploads] = useState<File[]>([]);
  const input = useRef<HTMLInputElement>(null);
  const items = state.document.items;
  const fitCreation = useRef<{ turnId: string; existing: Set<string> } | null>(null);
  useEffect(() => {
    const request = fitCreation.current;
    if (!request || !visible) return;
    if (stream.turnEnded(request.turnId)) {
      fitCreation.current = null;
      return;
    }
    if (!items.some((item) => item.kind === "generation" && !request.existing.has(item.id))) return;
    fitCreation.current = null;
    setBranchSeeds(null);
    setFit((value) => value + 1);
  }, [items, visible, stream]);
  const branchIds = branchSeeds ? canvasBranchIds(state.document, branchSeeds) : undefined;
  const blockedIds = blockedCanvasSteps(run);
  const selection = items.filter((item) => selected.includes(item.id));
  const canCut = !shared && state.ready && state.role === "owner";
  const openCut = useCallback(
    (card?: CanvasFileItem, files: ManagedFile[] = []) => {
      const doc = store.getSnapshot().document;
      cutTrigger.current =
        document.activeElement instanceof HTMLElement ? document.activeElement : null;
      setCut({ card, files, library: cutMedia(doc, canvasBoardItems(doc)) });
    },
    [store],
  );
  const selectedCard =
    selection.length === 1 && selection[0].kind === "file" && isCut(selection[0].file)
      ? selection[0]
      : undefined;
  const sources = useMemo(() => {
    if (!canCut || !selected.length) return [];
    const byId = new Map(state.document.items.map((item) => [item.id, item]));
    return cutMedia(
      state.document,
      selected.flatMap((id) => byId.get(id) ?? []),
    );
  }, [canCut, selected, state.document]);
  const [panel, setPanel] = useState<{ id: string; mode: "properties" | "editor" | "closed" }>();
  const dismiss = (id: string) => setPanel({ id, mode: "closed" });
  const inspected = selection.length === 1 && selection[0].kind !== "note" ? selection[0] : null;
  const sheetEnabled = !readonly && !shared;
  const sheet = sheetEnabled && inspected && hasGenerationSheet(inspected);
  const html = !shared && inspected?.kind === "file" && isHtmlFile(inspected.file);
  const mode =
    inspected && panel?.id === inspected.id ? panel.mode : sheet || html ? "closed" : "properties";
  const properties = !creating && !!inspected && mode === "properties";
  const editorId = !creating && sheet && mode === "editor" ? inspected.id : undefined;
  useEffect(() => {
    if (panel && (inspected?.id !== panel.id || !visible || creating)) setPanel(undefined);
  }, [panel, inspected?.id, visible, creating]);
  function editGeneration(id?: string) {
    if (!id) {
      if (inspected) dismiss(inspected.id);
      return;
    }
    onSelect([id]);
    if (!creating) setPanel({ id, mode: "editor" });
  }
  function openProperties() {
    if (inspected) setPanel({ id: inspected.id, mode: "properties" });
  }
  function locateCard(id: string, center = false) {
    setBranchSeeds(null);
    onSelect([id]);
    dismiss(id);
    setFocusRequest({ id, center });
  }
  function revealCreated(id: string) {
    if (creating) closeCreation();
    setBranchSeeds(null);
    onSelect([id]);
    const item = store.getSnapshot().document.items.find((item) => item.id === id);
    setPanel(sheetEnabled && item && hasGenerationSheet(item) ? { id, mode: "editor" } : undefined);
    setFocusRequest({ id });
  }
  const editSource =
    inspected?.kind === "file"
      ? inspected
      : inspected?.kind === "generation"
        ? versionFile(state.document, currentVersion(state.document, inspected))
        : undefined;
  const select = (ids: string[]) => {
    onSelect(ids);
    setPanel(undefined);
  };

  function duplicate() {
    try {
      const next = duplicateCanvasItems(state.document, selected);
      store.change(next);
      onSelect(next.items.slice(items.length).map((item) => item.id));
    } catch (error) {
      onError(errorMessage(error));
    }
  }
  async function exportBoard(format: CanvasExportFormat, options: CanvasExportOptions = {}) {
    if (exporting) return;
    setExporting(true);
    try {
      const blob =
        format === "json"
          ? new Blob([JSON.stringify(state.document, null, 2)], { type: "application/json" })
          : format === "zip"
            ? await canvasPackage(state.document, (id) => api.canvasFile(sessionId, id))
            : await exportCanvas(state.document, format, (id) => api.canvasFile(sessionId, id), {
                ...options,
                selected,
                layout: exportLayout.current,
              });
      downloadCanvas(blob, `morph-canvas-${sessionId}.${format}`);
    } catch (error) {
      onError(errorMessage(error));
    } finally {
      setExporting(false);
    }
  }
  function bindFileDrop(element: HTMLDivElement | null) {
    const target = canvas?.fileDrop;
    if (
      !target ||
      !element ||
      !visible ||
      shared ||
      !state.ready ||
      state.role !== "owner" ||
      editingImage ||
      cut
    )
      return;
    target.current = {
      element,
      drop(files, clientX, clientY) {
        const world = element.querySelector<HTMLElement>("[data-canvas-world]");
        if (!world) return;
        const rect = world.getBoundingClientRect();
        const zoom = Number(world.dataset.zoom);
        if (!(zoom > 0)) return;
        const point = toCanvas({ x: clientX, y: clientY }, { x: rect.left, y: rect.top, zoom });
        world.closest<HTMLElement>('[role="application"]')?.focus({ preventScroll: true });
        void onAddFiles(files, point)
          .then(() => setBranchSeeds(null))
          .catch((error: unknown) => onError(errorMessage(error)));
      },
    };
    return () => {
      target.current = null;
    };
  }

  async function upload(files: File[]) {
    if (uploadLock.current || !files.length || !state.ready || state.role !== "owner" || shared)
      return;
    if (canvasObjectCount(items) + files.length > CANVAS_LIMIT) {
      onError(t("canvas.aCanvasCanContainUpToItems", { 0: CANVAS_LIMIT }));
      return;
    }
    if (!starterDismissed && !canvasBoardItems(state.document).length) startCreation();
    uploadLock.current = true;
    setUploading(true);
    setFailedUploads([]);
    onError("");
    const failures: File[] = [];
    const messages: string[] = [];
    const uploaded: ManagedFile[] = [];
    for (const file of files) {
      try {
        if (file.size > assetLimit(file))
          throw new Error(
            t(
              assetLimit(file) === videoLimit
                ? "manager.videoLimit"
                : "canvas.uploadsAreLimitedTo64MiBPerFile",
            ),
          );
        uploaded.push(await stream.uploads.asset(sessionId, "canvas", file));
      } catch (error) {
        if (error instanceof UploadCancelled) continue;
        failures.push(file);
        messages.push(`${file.name}: ${errorMessage(error)}`);
      }
    }
    if (uploaded.length) {
      void client.invalidateQueries({ queryKey: ["session-files", sessionId] });
      try {
        await onAddFiles(uploaded);
      } catch (error) {
        messages.push(t("canvas.filesUploadedAddThemFromSessionFiles", { 0: errorMessage(error) }));
      }
    }
    setFailedUploads(failures);
    onError(messages.join(" "));
    uploadLock.current = false;
    setUploading(false);
  }
  function pick(event: ChangeEvent<HTMLInputElement>) {
    const files = Array.from(event.target.files ?? []);
    event.target.value = "";
    void upload(files);
  }

  const depthCreated = (id: string) => {
    select([id]);
    dismiss(id);
    void runner.run([id]);
  };
  function createFromReferences(type: CanvasGeneration["modality"]) {
    try {
      const doc = store.getSnapshot().document;
      const layout = exportLayout.current.length ? exportLayout.current : canvasBoardItems(doc);
      const next = createBesideSelection(doc, selection, layout, type, blockedIds);
      store.change(next.document);
      if (!store.getSnapshot().error) revealCreated(next.id);
    } catch (error) {
      onError(errorMessage(error));
    }
  }
  const selectionToolbar = selection.length > 0 && !creating && (
    <>
      {selection.length > 1 && (
        <span className="shrink-0 whitespace-nowrap px-1 text-caption text-muted-foreground">
          {t("canvas.selectionCount", { count: selection.length })}
        </span>
      )}
      {!shared &&
        state.role === "owner" &&
        selection.some((item) => item.kind !== "frame") &&
        (canLinkSelection(selection, blockedIds) ? (
          <CanvasReferenceMenu create={createFromReferences} onIntent={() => openCreation()} />
        ) : (
          <Button
            size="xs"
            onClick={() => openCreation()}
            aria-label={t("canvas.createFromSelection")}
          >
            <Sparkles />
            {t("canvas.createLabel")}
          </Button>
        ))}
      {canCut &&
        (selectedCard ||
          sources.some((file) => mediaType(file) === "video" || mediaType(file) === "image")) && (
          <Button size="xs" variant="ghost" onClick={() => openCut(selectedCard, sources)}>
            <Clapperboard />
            {t(selectedCard ? "cut.open" : "cut.create")}
          </Button>
        )}
      {!shared && state.role === "owner" && (
        <Button
          size="xs"
          variant="ghost"
          aria-label={t("canvas.useInMessage")}
          title={t("canvas.useInMessage")}
          onClick={() => onUse(selection)}
        >
          <MessageCirclePlus />
          <span className="hidden @min-[760px]/canvas:inline">{t("canvas.useInMessage")}</span>
        </Button>
      )}
      {inspected && (
        <Button
          size="xs"
          variant={properties ? "secondary" : "ghost"}
          aria-label={t("canvas.openItemProperties")}
          title={t("common.properties")}
          aria-pressed={properties}
          onClick={() => (properties ? dismiss(inspected.id) : openProperties())}
        >
          <SlidersHorizontal />
          <span className="hidden @min-[760px]/canvas:inline">{t("common.properties")}</span>
        </Button>
      )}
      {selection.length === 1 && !readonly && (
        <CanvasRename
          key={`rename:${selection[0].id}`}
          store={store}
          item={selection[0]}
          disabled={
            !!selection[0].locked ||
            (run.running && (!run.steps.length || blockedIds.includes(selection[0].id)))
          }
        />
      )}
      {!shared &&
        state.serverRuns &&
        state.role === "owner" &&
        inspected &&
        editSource?.file.mime.startsWith("video/") && (
          <CanvasDepth
            key={`depth:${inspected.id}`}
            store={store}
            source={inspected.id}
            disabled={!!(readonly || inspected.locked || run.running)}
            report={onError}
            created={depthCreated}
          />
        )}
      {!shared &&
        state.role === "owner" &&
        inspected &&
        editSource?.file.mime.startsWith("image/") && (
          <Button
            size="icon-xs"
            variant="ghost"
            aria-label={t("canvas.editSelectedImage")}
            title={t("common.editImage")}
            disabled={readonly || inspected.locked || run.running}
            onClick={() =>
              setEditingImage({
                source: structuredClone(editSource),
                referenceId: inspected.id,
              })
            }
          >
            <Pencil />
          </Button>
        )}
      <Button
        size="xs"
        variant="ghost"
        aria-label={t("canvas.duplicateSelectedCanvasItems")}
        title={t("common.duplicate")}
        disabled={readonly}
        onClick={duplicate}
      >
        <Copy />
        <span className="hidden @min-[760px]/canvas:inline">{t("common.duplicate")}</span>
      </Button>
      {!readonly && (
        <CanvasQuickTools
          key={selection.map((i) => i.id).join(":")}
          store={store}
          create={createFromReferences}
          selection={selection}
          layout={() => exportLayout.current}
          media={!shared && state.role === "owner"}
          blocked={blockedIds}
          report={onError}
          select={revealCreated}
        />
      )}
      <CanvasSelectionMenu store={store} selected={selected} onSelect={select} onError={onError} />
    </>
  );
  const collaboration = (
    <CanvasMenu
      label={t("canvas.shareAndDiscussCanvas")}
      align="end"
      trigger={
        <Button
          size="toolbar-icon"
          variant="ghost"
          aria-label={t("canvas.shareAndDiscussCanvas")}
          title={t("canvas.shareDiscussLabel")}
        >
          <Users />
        </Button>
      }
    >
      <CanvasCollaboration store={store} selected={selected} onError={onError} />
    </CanvasMenu>
  );
  return (
    <aside
      aria-label={t("canvas.canvasWorkspace")}
      className="@container/canvas flex h-full min-h-0 min-w-0 flex-col border-l border-border bg-background"
      onDragOver={(event) => {
        if (event.dataTransfer.types.includes("Files")) event.preventDefault();
      }}
      onDrop={(event) => {
        if (!event.dataTransfer.types.includes("Files")) return;
        event.preventDefault();
        event.stopPropagation();
        if (!cut) void upload(Array.from(event.dataTransfer.files));
      }}
      onPaste={(event) => {
        if (cut) return;
        if (
          (event.target as HTMLElement).closest(
            "textarea:not([data-creation-prompt]), input, [contenteditable=true]",
          )
        )
          return;
        const files = Array.from(event.clipboardData.files);
        if (!files.length) return;
        event.preventDefault();
        void upload(files);
      }}
    >
      <PanelHeader
        role="toolbar"
        aria-label={t("canvas.canvasToolbar")}
        className={cut && canCut ? "hidden" : undefined}
      >
        <PanelTitle className="mr-1 hidden shrink-0 items-center gap-1.5 @min-[600px]/canvas:flex">
          <PanelsTopLeft className="size-4 text-muted-foreground" />
          {t("common.canvas")}
        </PanelTitle>
        <CanvasStudio
          onGenerationCreated={revealCreated}
          onCreate={!shared && state.role === "owner" ? () => openCreation() : undefined}
          store={store}
          selected={selected}
          onSelect={select}
          onError={onError}
          onUpload={() => input.current?.click()}
          onFiles={() => setGallery(true)}
          onHtml={() => setHtmlPicker(true)}
          filesDisabled={state.role !== "owner" || !!shared}
          uploading={uploading}
        />
        <CanvasNavigator
          document={state.document}
          selected={selected}
          focused={!!branchSeeds}
          onReveal={locateCard}
          onFocus={() => {
            setBranchSeeds(branchSeeds ? null : [...selected]);
            setFit((value) => value + 1);
          }}
        />
        <div className="hidden items-center gap-0.5 @min-[760px]/canvas:flex">
          <Button
            size="toolbar-icon"
            variant="ghost"
            aria-label={t("canvas.undoCanvasChange")}
            title={t("canvas.undoCtrlZ")}
            disabled={!state.canUndo}
            onClick={store.undo}
          >
            <Undo2 />
          </Button>
          <Button
            size="toolbar-icon"
            variant="ghost"
            aria-label={t("canvas.redoCanvasChange")}
            title={t("canvas.redoCtrlShiftZ")}
            disabled={!state.canRedo}
            onClick={store.redo}
          >
            <Redo2 />
          </Button>
        </div>
        <span
          role="status"
          className="ml-auto flex min-w-0 items-center gap-1.5 text-caption text-muted-foreground"
          title={
            state.error
              ? t("common.notSaved")
              : state.dirty
                ? t("canvas.unsavedChanges")
                : t("common.saved")
          }
        >
          {state.operations && state.ready && (
            <span
              role="img"
              aria-label={
                state.live ? t("canvas.liveCollaboration") : t("canvas.pollingForChanges")
              }
              title={
                state.live
                  ? t("canvas.liveCollaboration")
                  : t("canvas.reconnectingToLiveCollaboration")
              }
              className={cn("size-1.5 rounded-full", state.live ? "bg-success" : "bg-warning")}
            />
          )}
          {state.saving || state.loading || uploading ? (
            <Loader2 className="size-3 animate-spin" />
          ) : !state.dirty && state.ready ? (
            <Check className="size-3 text-primary" />
          ) : (
            <span className="size-1.5 rounded-full bg-muted-foreground" />
          )}
          <span className="hidden truncate @min-[520px]/canvas:inline">
            {state.loading
              ? t("common.opening")
              : state.error
                ? t("common.notSaved")
                : state.saving
                  ? t("common.saving")
                  : state.dirty
                    ? t("common.unsaved")
                    : state.ready
                      ? t("common.saved")
                      : ""}
          </span>
        </span>
        <div className="hidden @min-[600px]/canvas:block">
          <CanvasRunControls store={store} selected={selected} />
        </div>
        <CanvasFinals store={store} onUse={!shared && state.role === "owner" ? onUse : undefined} />
        <CanvasProjectHistory store={store} onError={onError} />
        <div className="hidden @min-[600px]/canvas:block">{collaboration}</div>
        <CanvasBoardMenu
          extraActions={
            <>
              <CanvasRunControls store={store} selected={selected} />
              {collaboration}
            </>
          }
          store={store}
          selected={selected}
          onSelect={select}
          onError={onError}
          minimap={minimap}
          onMinimap={() => setMinimap((value) => !value)}
          exporting={exporting}
          onExport={(format, options) => void exportBoard(format, options)}
          allowCollect={!shared && state.role === "owner"}
          onArrange={(scope) => {
            if (arranging) return;
            setArranging(true);
            void tidyCanvas(store, scope === "selection" ? selected : [], exportLayout.current)
              .then(() => setFit((value) => value + 1))
              .catch((error) => onError(errorMessage(error)))
              .finally(() => setArranging(false));
          }}
          arranging={arranging}
        />
        <CloseButton
          size="toolbar-icon"
          aria-label={t("common.closeCanvas")}
          title={t("canvas.backToConversation")}
          onClick={onClose}
        />
      </PanelHeader>
      <Input
        ref={input}
        type="file"
        multiple
        aria-label={t("canvas.uploadCanvasFiles")}
        className="hidden"
        onChange={pick}
      />
      <div className="relative flex min-h-0 flex-1">
        <div className="@container/board relative flex min-h-0 min-w-0 flex-1" ref={bindFileDrop}>
          <CanvasNotifications store={store} onLocate={(id) => locateCard(id, true)}>
            {state.conflicts.length > 0 && (
              <div className="flex flex-wrap gap-2 bg-warning/10 p-3 text-xs">
                <span className="w-full">
                  {state.conflicts.length}{" "}
                  {t("canvas.conflictingChangesChooseExplicitlyOtherCollaboratorsUnrelatedEdits")}
                </span>
                <Button size="xs" variant="outline" onClick={() => store.resolveConflict(true)}>
                  {t("canvas.keepMyConflictingChanges")}
                </Button>
                <Button size="xs" variant="outline" onClick={() => store.resolveConflict(false)}>
                  {t("canvas.useSavedBoard")}
                </Button>
              </div>
            )}
            {(state.error || error) && (
              <Notice className="flex flex-wrap items-center gap-2">
                <span className="min-w-0 flex-1 break-words">{state.error || error}</span>
                {state.error && (
                  <Button
                    size="xs"
                    variant="outline"
                    disabled={state.saving || state.loading}
                    onClick={() => void (state.ready ? store.flush() : store.load())}
                  >
                    {state.ready ? t("common.retrySave") : t("common.retryOpening")}
                  </Button>
                )}
                {failedUploads.length > 0 && (
                  <Button
                    size="xs"
                    variant="outline"
                    disabled={uploading}
                    onClick={() => void upload(failedUploads)}
                  >
                    {t("canvas.retryFailedUploads")}
                  </Button>
                )}
                {!state.error && (
                  <Button
                    size="icon-xs"
                    variant="ghost"
                    aria-label={t("canvas.dismissCanvasError")}
                    onClick={() => onError("")}
                  >
                    <X />
                  </Button>
                )}
              </Notice>
            )}
            {branchSeeds && (
              <div
                role="status"
                className="flex items-center gap-2 px-3 py-1 text-caption text-muted-foreground"
              >
                <span className="min-w-0 flex-1 truncate">
                  {t("canvas.focusedBranch")} {branchIds?.length ?? 0} {t("common.of")}{" "}
                  {canvasBoardItems(state.document).length}{" "}
                  {t("canvas.cardsInputsAndDownstreamResults")}
                </span>
                <Button
                  size="xs"
                  variant="ghost"
                  onClick={() => {
                    setBranchSeeds(null);
                    setFit((value) => value + 1);
                  }}
                >
                  {t("canvas.showEntireCanvas")}
                </Button>
              </div>
            )}
            {!!presence.peers.length && (
              <p role="status" className="px-3 py-1 text-caption text-muted-foreground">
                {t("canvas.onThisBoard")}{" "}
                {presence.peers
                  .map((peer) => peer.value.username || t("common.collaborator"))
                  .join(", ")}
              </p>
            )}
            {state.recovered && state.dirty && (
              <p role="status" className="px-3 py-2 text-xs">
                {t("canvas.recoveredAnUnsavedLocalDraftReviewItBefore")}
              </p>
            )}
            {state.recoveryError && (
              <p role="status" className="px-3 py-2 text-xs text-destructive">
                {state.recoveryError}
              </p>
            )}
          </CanvasNotifications>
          <OpenCut.Provider value={canCut ? openCut : undefined}>
            <div className="contents" inert={editingImage || cut ? true : undefined}>
              {state.ready ? (
                <CanvasViewport
                  catalog={catalog}
                  selectionToolbar={selectionToolbar}
                  onDepthCreated={
                    !shared &&
                    state.serverRuns &&
                    state.role === "owner" &&
                    !run.running &&
                    !creating
                      ? depthCreated
                      : undefined
                  }
                  onLayout={onLayout}
                  peers={presence.peers}
                  onCursor={presence.onCursor}
                  onDragPreview={presence.onDrag}
                  sessionId={sessionId}
                  store={store}
                  items={items}
                  selected={selected}
                  onSelect={onSelect}
                  fitVersion={fit}
                  focusRequest={focusRequest}
                  focusedIds={branchIds}
                  blockedIds={blockedIds}
                  onReveal={(id) => {
                    if (branchIds && !branchIds.includes(id)) setBranchSeeds(null);
                  }}
                  visible={visible && !cut}
                  minimap={minimap}
                  onProperties={openProperties}
                  editorId={editorId}
                  onEditGeneration={sheetEnabled ? editGeneration : undefined}
                  onUse={!shared && state.role === "owner" ? onUse : undefined}
                  onUpload={
                    !shared && state.role === "owner" ? () => input.current?.click() : undefined
                  }
                  onError={onError}
                />
              ) : (
                <div
                  role="status"
                  className="flex flex-1 items-center justify-center text-sm text-muted-foreground"
                >
                  {state.loading ? t("canvas.openingYourCanvas") : t("canvas.canvasUnavailable")}
                </div>
              )}
              {state.ready &&
                !shared &&
                state.role === "owner" &&
                (creating || (!canvasBoardItems(state.document).length && !starterDismissed)) && (
                  <CanvasCreation
                    inputRef={creationInput}
                    type={creationType}
                    onConfigure={openCreation}
                    catalog={catalog}
                    store={store}
                    references={selected}
                    onReferencesChange={onSelect}
                    onStart={startCreation}
                    uploading={uploading}
                    onUpload={() => input.current?.click()}
                    onFiles={() => setGallery(true)}
                    onClose={closeCreation}
                    onSubmitted={(turnId) => {
                      fitCreation.current = {
                        turnId,
                        existing: new Set(items.map((item) => item.id)),
                      };
                    }}
                    onCreated={(id) => {
                      closeCreation();
                      onSelect([id]);
                      dismiss(id);
                      void runner.run([id]);
                    }}
                  />
                )}
            </div>
          </OpenCut.Provider>
          {cut && canCut && (
            <CanvasCut
              request={cut}
              visible={visible}
              store={store}
              onClose={(id) => {
                setCut(undefined);
                if (id) locateCard(id);
              }}
            />
          )}
          {editingImage && (
            <CanvasImageEdit
              store={store}
              key={editingImage.source.id}
              source={editingImage.source}
              referenceId={editingImage.referenceId}
              onClose={() => setEditingImage(null)}
              onContinue={(source, referenceId) =>
                setEditingImage({ source: structuredClone(source), referenceId })
              }
              onCreated={(id) => {
                select([id]);
                dismiss(id);
              }}
            />
          )}
        </div>
        {state.ready && properties && !editingImage && !cut && (
          <CanvasWorkflowPanel
            key={inspected.id}
            onLocate={(id) => locateCard(canvasReferenceCard(state.document, id)?.id ?? id)}
            catalog={catalog}
            store={store}
            selected={selected}
            onGenerationCreated={revealCreated}
            onClose={() => dismiss(inspected.id)}
          />
        )}
      </div>
      {htmlPicker && visible && !shared && state.ready && state.role === "owner" && (
        <CanvasHtmlPicker
          sessionId={sessionId}
          existing={
            new Set(items.flatMap((item) => (item.kind === "file" ? [fileKey(item.file)] : [])))
          }
          onClose={() => setHtmlPicker(false)}
          onAdd={async (file) => {
            if (file instanceof File && canvasObjectCount(items) >= CANVAS_LIMIT)
              throw new Error(t("canvas.aCanvasCanContainUpToItems", { 0: CANVAS_LIMIT }));
            const page =
              file instanceof File ? await stream.uploads.asset(sessionId, "canvas", file) : file;
            if (file instanceof File)
              void client.invalidateQueries({ queryKey: ["session-files", sessionId] });
            await onAddFiles([page]);
            setBranchSeeds(null);
          }}
        />
      )}
      {gallery && (
        <CanvasFiles
          sessionId={sessionId}
          onClose={() => setGallery(false)}
          enabled={visible}
          items={items}
          onAdd={(files) =>
            onAddFiles(files).catch((error: unknown) => onError(errorMessage(error)))
          }
        />
      )}
    </aside>
  );
}
