import { useQuery, useQueryClient } from "@tanstack/react-query";
import {
  Check,
  Copy,
  CornerDownLeft,
  Loader2,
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
  useCallback,
  useEffect,
  useRef,
  useState,
  useSyncExternalStore,
} from "react";
import { FileThumbnail } from "@/components/files/file-thumbnail";
import { PanelHeader } from "@/components/ui/panel-header";
import { useCanvasPresence } from "@/hooks/use-canvas-presence";
import { useFilePages } from "@/hooks/use-file-pages";
import { useSessionStreams } from "@/hooks/use-session-stream";
import { api, errorMessage } from "@/lib/api";
import { CANVAS_LIMIT, type CanvasItem, canvasObjectCount } from "@/lib/canvas";
import { duplicateCanvasItems } from "@/lib/canvas-commands";
import { useCanvas } from "@/lib/canvas-context";
import {
  type CanvasFileItem,
  canvasBoardItems,
  currentVersion,
  generationVersions,
  versionFile,
} from "@/lib/canvas-creative";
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
import { fileKey, type ManagedFile } from "@/lib/files";
import { cn } from "@/lib/utils";
import { CanvasButton as Button } from "./canvas-button";
import { CanvasCollaboration } from "./canvas-collaboration";
import { CanvasCreation, CanvasFinals } from "./canvas-creation";
import { CanvasDepth } from "./canvas-depth";
import { CanvasImageEdit } from "./canvas-image-edit";
import { CanvasProjectHistory } from "./canvas-library";
import { CanvasMenu } from "./canvas-menu";
import { CanvasNavigator } from "./canvas-navigator";
import { CanvasQuickTools } from "./canvas-quick-tools";
import { CanvasBoardMenu, CanvasSelectionMenu, CanvasStudio } from "./canvas-studio";
import { CanvasViewport } from "./canvas-viewport";
import {
  CanvasRunControls,
  CanvasWorkflowNotice,
  CanvasWorkflowPanel,
} from "./canvas-workflow-panel";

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
  const query = useFilePages(sessionId, "session", "workspace", "", enabled);
  const existing = new Set(
    items.flatMap((item) => (item.kind === "file" ? [fileKey(item.file)] : [])),
  );
  return (
    <section
      aria-label="Canvas session files"
      className="flex h-48 shrink-0 flex-col border-t border-border bg-card"
    >
      <header className="flex items-center gap-2 px-4 py-2 text-xs">
        <h3 className="flex-1 font-medium">Files from this conversation</h3>
        <Button
          size="sm"
          variant="ghost"
          disabled={query.isFetching}
          onClick={() => void query.refresh()}
        >
          Refresh
        </Button>
        <Button size="icon-sm" variant="ghost" aria-label="Close session files" onClick={onClose}>
          <X />
        </Button>
      </header>
      <div className="flex flex-1 items-start gap-3 overflow-x-auto px-4 pb-3">
        {query.entries.map((file) => (
          <button
            key={fileKey(file)}
            type="button"
            aria-label={`Add ${file.name} to canvas`}
            className="relative w-28 shrink-0 rounded-lg text-left outline-none focus-visible:ring-2 focus-visible:ring-ring"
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
                aria-label="Already on canvas"
              />
            )}
            <span className="mt-1.5 block truncate text-xs" title={file.name}>
              {file.name}
            </span>
          </button>
        ))}
        {query.isPending && (
          <p role="status" className="py-4 text-xs text-muted-foreground">
            Loading session files…
          </p>
        )}
        {query.error && (
          <div role="alert" className="py-4 text-xs text-destructive">
            Could not load files: {errorMessage(query.error)}{" "}
            <Button size="sm" variant="ghost" onClick={() => void query.refresh()}>
              Retry
            </Button>
          </div>
        )}
        {query.isSuccess && !query.entries.length && (
          <p className="py-4 text-xs text-muted-foreground">
            {query.hasMore
              ? "No files in this batch. Load more to check earlier files."
              : "Uploaded references and generated results will appear here."}
          </p>
        )}
        {query.hasMore && (
          <Button
            size="sm"
            variant="outline"
            disabled={query.isFetchingNextPage}
            onClick={() => void query.loadMore()}
          >
            Load more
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
  fitVersion,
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
  fitVersion: number;
  referenceFocus?: { id?: string; template?: string; version: number };
  onAddFiles: (files: ManagedFile[]) => Promise<void>;
  onClose: () => void;
  onUse: (items: CanvasItem[]) => void;
  error: string;
  onError: (error: string) => void;
}) {
  const client = useQueryClient();
  const catalog = useQuery({
    queryKey: ["canvas-models", sessionId],
    queryFn: () => api.canvasModels(sessionId),
    enabled: visible && state.serverRuns && state.role === "owner",
    staleTime: 60_000,
    retry: false,
  }).data?.model_catalog;
  const runner = useSessionStreams().get(sessionId).canvasWorkflow;
  const run = useSyncExternalStore(runner.subscribe, runner.getSnapshot);
  const [starterDismissed, setStarterDismissed] = useState(false);
  function startCreation() {
    if (!creating) onCreatingChange(true);
  }
  function closeCreation() {
    onCreatingChange(false);
    setStarterDismissed(true);
  }
  const [focusId, setFocusId] = useState<string>();
  const [focusRequest, setFocusRequest] = useState(0);
  const [branchSeeds, setBranchSeeds] = useState<string[] | null>(null);
  const revealedReference = useRef(0);
  useEffect(() => {
    if (!referenceFocus || !state.ready || revealedReference.current === referenceFocus.version)
      return;
    revealedReference.current = referenceFocus.version;
    setBranchSeeds(null);
    if (referenceFocus.id) {
      if (!state.document.items.some((item) => item.id === referenceFocus.id)) {
        onError("This referenced card is no longer available.");
        return;
      }
      const owner = state.document.items.find(
        (item) =>
          item.kind === "generation" &&
          generationVersions(state.document, item).some(
            (version) => version.file_id === referenceFocus.id,
          ),
      );
      const id = owner?.id ?? referenceFocus.id;
      onSelect([id]);
      setFocusId(id);
      setFocusRequest((value) => value + 1);
    } else {
      onSelect([]);
      setFit((value) => value + 1);
    }
  }, [referenceFocus, state.ready, state.document, onError, onSelect]);
  const [gallery, setGallery] = useState(false);
  const [minimap, setMinimap] = useState(false);
  const exportLayout = useRef<CanvasItem[]>([]);
  const onLayout = useCallback((items: CanvasItem[]) => {
    exportLayout.current = items;
  }, []);
  const [exporting, setExporting] = useState(false);
  const [arranging, setArranging] = useState(false);
  const [editingImage, setEditingImage] = useState<{
    source: CanvasFileItem;
    referenceId: string;
  } | null>(null);
  const shared = useCanvas()?.shared;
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
  const branchIds = branchSeeds ? canvasBranchIds(state.document, branchSeeds) : undefined;
  const blockedIds = run.running
    ? run.steps
        .filter(
          (step) =>
            !["completed", "reused", "cancelled", "failed", "blocked"].includes(step.status),
        )
        .map((step) => step.node_id)
    : [];
  const selection = items.filter((item) => selected.includes(item.id));
  const [dismissed, setDismissed] = useState<string | null>(null);
  const inspected = selection.length === 1 && selection[0].kind !== "note" ? selection[0] : null;
  const properties = !creating && !!inspected && dismissed !== inspected.id;
  const editSource =
    inspected?.kind === "file"
      ? inspected
      : inspected?.kind === "generation"
        ? versionFile(state.document, currentVersion(state.document, inspected))
        : undefined;
  const select = (ids: string[]) => {
    onSelect(ids);
    setDismissed(null);
  };

  function duplicate() {
    try {
      const next = duplicateCanvasItems(state.document, selected);
      store.change(next);
      onSelect(next.items.slice(items.length).map((item) => item.id));
      setFit((value) => value + 1);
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
  async function upload(files: File[]) {
    if (uploadLock.current || !files.length || !state.ready || state.role !== "owner" || shared)
      return;
    if (canvasObjectCount(items) + files.length > CANVAS_LIMIT) {
      onError(`A canvas can contain up to ${CANVAS_LIMIT} items.`);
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
        if (file.size > 64 * 1024 * 1024)
          throw new Error("Uploads are limited to 64 MiB per file.");
        uploaded.push(await api.uploadFile(sessionId, file));
      } catch (error) {
        failures.push(file);
        messages.push(`${file.name}: ${errorMessage(error)}`);
      }
    }
    if (uploaded.length) {
      void client.invalidateQueries({ queryKey: ["session-files", sessionId] });
      try {
        await onAddFiles(uploaded);
      } catch (error) {
        messages.push(`Files uploaded. Add them from Session files. ${errorMessage(error)}`);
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
    setFocusId(id);
    setDismissed(id);
    void runner.run([id]);
  };
  const selectionToolbar = selection.length > 0 && !creating && (
    <>
      {selection.length > 1 && (
        <span className="shrink-0 whitespace-nowrap px-1 text-[10px] text-muted-foreground">
          {selection.length} selected
        </span>
      )}
      {!shared && state.role === "owner" && selection.some((item) => item.kind !== "frame") && (
        <Button size="sm" onClick={startCreation} aria-label="Create from selection">
          <Sparkles />
          Create
        </Button>
      )}
      {!shared && state.role === "owner" && (
        <Button
          size="sm"
          variant="ghost"
          aria-label="Use in message"
          title="Use in message"
          onClick={() => onUse(selection)}
        >
          <CornerDownLeft />
          <span className="hidden @min-[760px]/canvas:inline">Use in message</span>
        </Button>
      )}
      {inspected && (
        <Button
          size="sm"
          variant={properties ? "secondary" : "ghost"}
          aria-label="Open item properties"
          title="Properties"
          aria-pressed={properties}
          onClick={() => setDismissed(properties ? inspected.id : null)}
        >
          <SlidersHorizontal />
          <span className="hidden @min-[760px]/canvas:inline">Properties</span>
        </Button>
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
            size="icon-sm"
            variant="ghost"
            aria-label="Edit selected image"
            title="Edit image"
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
        size="icon-sm"
        variant="ghost"
        aria-label="Duplicate selected canvas items"
        title="Duplicate"
        disabled={readonly}
        onClick={duplicate}
      >
        <Copy />
      </Button>
      {!readonly && (
        <CanvasQuickTools
          key={selection.map((i) => i.id).join(":")}
          store={store}
          selection={selection}
          layout={() => exportLayout.current}
          media={!shared && state.role === "owner"}
          blocked={blockedIds}
          report={onError}
          select={(id) => {
            setBranchSeeds(null);
            select([id]);
            setFocusId(id);
            setFocusRequest((n) => n + 1);
          }}
        />
      )}
      <CanvasSelectionMenu
        store={store}
        selected={selected}
        onSelect={select}
        onFit={() => setFit((value) => value + 1)}
        onError={onError}
      />
    </>
  );
  const collaboration = (
    <CanvasMenu
      label="Share and discuss canvas"
      align="end"
      trigger={
        <Button
          size="icon-sm"
          variant="ghost"
          aria-label="Share and discuss canvas"
          title="Share & discuss"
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
      aria-label="Canvas workspace"
      className="@container/canvas flex h-full min-h-0 min-w-0 flex-col border-l border-border bg-background"
      onDragOver={(event) => {
        if (event.dataTransfer.types.includes("Files")) event.preventDefault();
      }}
      onDrop={(event) => {
        if (!event.dataTransfer.types.includes("Files")) return;
        event.preventDefault();
        event.stopPropagation();
        void upload(Array.from(event.dataTransfer.files));
      }}
      onPaste={(event) => {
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
      <PanelHeader role="toolbar" aria-label="Canvas toolbar">
        <h2 className="mr-1 hidden items-center gap-1.5 text-xs font-medium @min-[600px]/canvas:flex">
          <PanelsTopLeft className="size-4 text-muted-foreground" />
          Canvas
        </h2>
        {!shared && state.role === "owner" && (
          <Button
            size="sm"
            disabled={readonly}
            onClick={startCreation}
            aria-label="Start a creation"
          >
            <Sparkles />
            <span className="hidden @min-[480px]/canvas:inline">Create</span>
          </Button>
        )}
        <CanvasStudio
          store={store}
          selected={selected}
          onSelect={select}
          onFit={() => setFit((value) => value + 1)}
          onError={onError}
          onUpload={() => input.current?.click()}
          onFiles={() => setGallery(true)}
          filesDisabled={state.role !== "owner" || !!shared}
          uploading={uploading}
        />
        <CanvasNavigator
          document={state.document}
          selected={selected}
          focused={!!branchSeeds}
          onReveal={(id) => {
            setBranchSeeds(null);
            onSelect([id]);
            setDismissed(id);
            setFocusId(id);
            setFocusRequest((value) => value + 1);
          }}
          onFocus={() => {
            setBranchSeeds(branchSeeds ? null : [...selected]);
            setFit((value) => value + 1);
          }}
        />
        <div className="hidden items-center gap-0.5 @min-[760px]/canvas:flex">
          <Button
            size="icon-sm"
            variant="ghost"
            aria-label="Undo canvas change"
            title="Undo (⌘/Ctrl Z)"
            disabled={!state.canUndo}
            onClick={store.undo}
          >
            <Undo2 />
          </Button>
          <Button
            size="icon-sm"
            variant="ghost"
            aria-label="Redo canvas change"
            title="Redo (⌘/Ctrl Shift Z)"
            disabled={!state.canRedo}
            onClick={store.redo}
          >
            <Redo2 />
          </Button>
        </div>
        <span
          role="status"
          className="ml-auto flex min-w-0 items-center gap-1.5 text-[11px] text-muted-foreground"
          title={state.error ? "Not saved" : state.dirty ? "Unsaved changes" : "Saved"}
        >
          {state.operations && state.ready && (
            <span
              role="img"
              aria-label={state.live ? "Live collaboration" : "Polling for changes"}
              title={state.live ? "Live collaboration" : "Reconnecting to live collaboration"}
              className={cn("size-1.5 rounded-full", state.live ? "bg-teal-500" : "bg-amber-500")}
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
              ? "Opening…"
              : state.error
                ? "Not saved"
                : state.saving
                  ? "Saving…"
                  : state.dirty
                    ? "Unsaved"
                    : state.ready
                      ? "Saved"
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
          onFit={() => setFit((value) => value + 1)}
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
        <Button
          size="icon-sm"
          variant="ghost"
          aria-label="Close canvas"
          title="Back to conversation"
          onClick={onClose}
        >
          <X />
        </Button>
      </PanelHeader>
      <input
        ref={input}
        type="file"
        multiple
        aria-label="Upload canvas files"
        className="hidden"
        onChange={pick}
      />
      <div className="relative flex min-h-0 flex-1">
        <div className="relative flex min-h-0 min-w-0 flex-1">
          <section
            aria-label="Canvas notifications"
            className="absolute inset-x-3 top-3 z-40 mx-auto max-h-[40%] w-fit max-w-[min(36rem,calc(100%-1.5rem))] divide-y divide-border overflow-y-auto overscroll-contain rounded-xl border border-border bg-card text-card-foreground shadow-md [overflow-wrap:anywhere] empty:hidden"
          >
            {state.conflicts.length > 0 && (
              <div className="flex flex-wrap gap-2 bg-warning/10 p-3 text-xs">
                <span className="w-full">
                  {state.conflicts.length} conflicting changes. Choose explicitly; other
                  collaborators' unrelated edits are retained.
                </span>
                <Button size="sm" variant="outline" onClick={() => store.resolveConflict(true)}>
                  Keep my conflicting changes
                </Button>
                <Button size="sm" variant="outline" onClick={() => store.resolveConflict(false)}>
                  Use saved board
                </Button>
              </div>
            )}
            {(state.error || error) && (
              <div
                role="alert"
                className="flex flex-wrap items-center gap-2 bg-destructive/5 px-3 py-2 text-xs text-destructive"
              >
                <span className="min-w-0 flex-1 break-words">{state.error || error}</span>
                {state.error && (
                  <Button
                    size="sm"
                    variant="outline"
                    disabled={state.saving || state.loading}
                    onClick={() => void (state.ready ? store.flush() : store.load())}
                  >
                    {state.ready ? "Retry save" : "Retry opening"}
                  </Button>
                )}
                {failedUploads.length > 0 && (
                  <Button
                    size="sm"
                    variant="outline"
                    disabled={uploading}
                    onClick={() => void upload(failedUploads)}
                  >
                    Retry failed uploads
                  </Button>
                )}
                {!state.error && (
                  <Button
                    size="icon-sm"
                    variant="ghost"
                    aria-label="Dismiss canvas error"
                    onClick={() => onError("")}
                  >
                    <X />
                  </Button>
                )}
              </div>
            )}
            <CanvasWorkflowNotice store={store} />
            {branchSeeds && (
              <div
                role="status"
                className="flex items-center gap-2 px-3 py-1 text-[11px] text-muted-foreground"
              >
                <span className="min-w-0 flex-1 truncate">
                  Focused branch · {branchIds?.length ?? 0} of{" "}
                  {canvasBoardItems(state.document).length} cards · inputs and downstream results
                </span>
                <Button
                  size="sm"
                  variant="ghost"
                  onClick={() => {
                    setBranchSeeds(null);
                    setFit((value) => value + 1);
                  }}
                >
                  Show entire canvas
                </Button>
              </div>
            )}
            {!!presence.peers.length && (
              <p role="status" className="px-3 py-1 text-[11px] text-muted-foreground">
                On this board:{" "}
                {presence.peers.map((peer) => peer.value.username || "Collaborator").join(", ")}
              </p>
            )}
            {state.recovered && state.dirty && (
              <p role="status" className="px-3 py-2 text-xs">
                Recovered an unsaved local draft. Review it before continuing.
              </p>
            )}
            {state.recoveryError && (
              <p role="status" className="px-3 py-2 text-xs text-destructive">
                {state.recoveryError}
              </p>
            )}
          </section>
          <div className="contents" inert={editingImage ? true : undefined}>
            {state.ready ? (
              <CanvasViewport
                catalog={catalog}
                selectionToolbar={selectionToolbar}
                onDepthCreated={
                  !shared && state.serverRuns && state.role === "owner" && !run.running && !creating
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
                fitVersion={fitVersion + fit}
                focusId={focusId}
                focusVersion={focusRequest}
                focusedIds={branchIds}
                blockedIds={blockedIds}
                onReveal={(id) => {
                  if (branchIds && !branchIds.includes(id)) setBranchSeeds(null);
                }}
                visible={visible}
                minimap={minimap}
                onProperties={() => setDismissed(null)}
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
                {state.loading ? "Opening your canvas…" : "Canvas unavailable"}
              </div>
            )}
            {state.ready &&
              !shared &&
              state.role === "owner" &&
              (creating || (!canvasBoardItems(state.document).length && !starterDismissed)) && (
                <CanvasCreation
                  catalog={catalog}
                  store={store}
                  references={selected}
                  onReferencesChange={onSelect}
                  onStart={startCreation}
                  uploading={uploading}
                  onUpload={() => input.current?.click()}
                  onFiles={() => setGallery(true)}
                  onClose={closeCreation}
                  onCreated={(id) => {
                    closeCreation();
                    onSelect([id]);
                    setDismissed(id);
                    setFocusId(id);
                    void runner.run([id]);
                  }}
                />
              )}
          </div>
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
                setFocusId(id);
                setDismissed(id);
              }}
            />
          )}
        </div>
        {state.ready && properties && !editingImage && (
          <CanvasWorkflowPanel
            key={inspected.id}
            onLocate={(id) => {
              setBranchSeeds(null);
              setFocusId(id);
              setFocusRequest((n) => n + 1);
            }}
            catalog={catalog}
            store={store}
            selected={selected}
            onSelect={select}
            onClose={() => setDismissed(inspected?.id ?? null)}
          />
        )}
      </div>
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
