import { MessageSquare, PanelsTopLeft } from "lucide-react";
import {
  type CSSProperties,
  type ReactNode,
  useCallback,
  useContext,
  useEffect,
  useId,
  useMemo,
  useRef,
  useState,
  useSyncExternalStore,
} from "react";
import { createPortal } from "react-dom";
import { FileManagerProvider } from "@/components/files/file-manager-provider";
import { Button } from "@/components/ui/button";
import { PanelResizeHandle } from "@/components/ui/panel-resize-handle";
import { PanelToggle } from "@/components/ui/panel-toggle";
import { usePanelPreference } from "@/hooks/use-panel-preference";
import { ChatToggleTargetContext, usePanelWidth } from "@/hooks/use-panel-width";
import { useSessionStreams } from "@/hooks/use-session-stream";
import { useMessages } from "@/i18n";
import { api, errorMessage } from "@/lib/api";
import {
  bounds,
  CANVAS_LIMIT,
  type CanvasItem,
  canvasFile,
  canvasObjectCount,
  type Point,
} from "@/lib/canvas";
import { CanvasContext, type CanvasFileDrop, useCanvas } from "@/lib/canvas-context";
import { sameCanvasFile } from "@/lib/canvas-creative";
import { isHtmlFile, type ManagedFile } from "@/lib/files";
import { canvasInputResources, canvasReference } from "@/lib/input-resources";
import { ThumbnailCache } from "@/lib/thumbnail-cache";
import { cn } from "@/lib/utils";
import { CanvasPanel } from "./canvas-panel";

const collapseDistance = 24;

export function CanvasWorkspace({
  sessionId,
  children,
  shared = false,
  onExit,
}: {
  sessionId: string;
  children: ReactNode;
  shared?: boolean;
  onExit?: () => void;
}) {
  const t = useMessages();

  const stream = useSessionStreams().get(sessionId);
  const store = stream.canvas;
  const state = useSyncExternalStore(store.subscribe, store.getSnapshot);
  const seenArtifacts = useRef(new Set<string>());
  const [visible, setVisible] = usePanelPreference(
    shared ? null : `morph.panel-open.canvas.${sessionId}`,
    shared,
  );
  const [visited, setVisited] = useState(visible);
  const [{ ids: selected, creating }, setSelection] = useState({
    ids: [] as string[],
    creating: false,
  });
  const setSelected = useCallback((ids: string[]) => {
    setSelection((current) => ({ ...current, ids }));
  }, []);
  const [referenceFocus, setReferenceFocus] = useState<{
    id?: string;
    template?: string;
    version: number;
  }>();
  const [error, setError] = useState("");
  const container = useRef<HTMLDivElement>(null);
  const panel = usePanelWidth("chat", container);
  const chatId = useId();
  const chatTarget = useContext(ChatToggleTargetContext);
  const [chatCollapsed, setChatCollapsed] = usePanelPreference(
    shared ? null : `morph.chat-collapsed.${sessionId}`,
  );
  const split = visible && !shared && panel.fits;
  const chatHidden = shared || (visible && (!split || chatCollapsed || panel.collapsing));
  const chatLabel = chatCollapsed ? t("common.showChat") : t("common.hideChat");
  const showChat = () => {
    panel.commit(panel.min);
    setChatCollapsed(false);
  };
  const open = useCallback(() => {
    setVisited(true);
    setVisible(true);
  }, [setVisible]);
  const close = useCallback(() => {
    setVisible(false);
    if (shared) onExit?.();
  }, [shared, onExit, setVisible]);
  const reveal = useCallback(
    (uri: string) => {
      const reference = canvasReference(uri, sessionId);
      if (!reference || reference.session !== sessionId) return;
      open();
      setReferenceFocus((value) => ({
        id: reference.item,
        template: reference.template,
        version: (value?.version ?? 0) + 1,
      }));
    },
    [open, sessionId],
  );
  useEffect(() => {
    const uri = new URLSearchParams(window.location.search).get("resource");
    if (uri) reveal(uri);
  }, [reveal]);
  useEffect(() => {
    if (visible) void store.load();
  }, [visible, store]);
  useEffect(() => {
    if (visible && state.ready && state.operations) return store.connect();
  }, [visible, state.ready, state.operations, store]);
  useEffect(() => {
    if (!visible || !state.ready) return;
    let lastCheck = performance.now();
    const synchronize = () => {
      lastCheck = performance.now();
      const state = store.getSnapshot();
      if (!state.live) void store.sync();
      void stream.canvasWorkflow.syncRemote();
    };
    const timer = setInterval(() => {
      if (document.visibilityState === "hidden") return;
      const run = stream.canvasWorkflow.getSnapshot();
      const live = store.getSnapshot().live && stream.getSnapshot().state.connection === "live";
      // Accepted runs poll themselves. Idle connected boards also receive SSE
      // updates, so only keep a slower fallback in case a notification is lost.
      if (
        (live || (run.running && run.remoteStatus)) &&
        !run.unconfirmedId &&
        performance.now() - lastCheck < 15_000
      )
        return;
      synchronize();
    }, 1500);
    void stream.canvasWorkflow.syncRemote();
    window.addEventListener("focus", synchronize);
    return () => {
      clearInterval(timer);
      window.removeEventListener("focus", synchronize);
    };
  }, [visible, state.ready, store, stream]);

  useEffect(() => {
    const beforeUnload = (event: BeforeUnloadEvent) => {
      const state = store.getSnapshot();
      if (!state.dirty && !state.saving) return;
      event.preventDefault();
      event.returnValue = "";
    };
    window.addEventListener("beforeunload", beforeUnload);
    return () => {
      window.removeEventListener("beforeunload", beforeUnload);
      void store.flush();
    };
  }, [store]);

  const fileDrop = useRef<CanvasFileDrop | null>(null);
  const addFiles = useCallback(
    async (files: ManagedFile[], reveal = true, point?: Point) => {
      if (reveal) open();
      await store.load();
      const state = store.getSnapshot();
      if (!state.ready) throw new Error(t("canvas.openTheCanvasSuccessfullyBeforeAddingFiles"));
      if (point && state.role !== "owner") return;
      const items = state.document.items;
      const paths = new Set<string>();
      const artifacts = new Set<string>();
      const additions = files.filter((file) => {
        if (file.type !== "file") return false;
        const path = `${file.root}:${file.path}`;
        const duplicate = paths.has(path) || (file.artifact && artifacts.has(file.artifact));
        paths.add(path);
        if (file.artifact) artifacts.add(file.artifact);
        return !duplicate;
      });
      if (
        canvasObjectCount(items) +
          additions.filter(
            (file) =>
              !items.some((item) => item.kind === "file" && sameCanvasFile(item.file, file)),
          ).length >
        CANVAS_LIMIT
      )
        throw new Error(t("canvas.aCanvasCanContainUpToItems", { 0: CANVAS_LIMIT }));
      const rect = point ? null : bounds(items);
      const hasHtml = additions.some(isHtmlFile);
      const width = hasHtml ? 640 : 280,
        height = hasHtml ? 480 : 240,
        gutter = 32;
      const left = point ? point.x - width / 2 : rect ? rect.x + rect.width + 48 : 0;
      const top = point ? point.y - height / 2 : (rect?.y ?? 0);
      const added: CanvasItem[] = [];
      const selection: string[] = [];
      for (const file of additions) {
        const current = items.find(
          (item) => item.kind === "file" && sameCanvasFile(item.file, file),
        );
        if (current) selection.push(current.id);
        else {
          const id = crypto.randomUUID();
          added.push({
            id,
            kind: "file",
            file: canvasFile(file),
            x: Math.max(-100_000, Math.min(100_000, left + (added.length % 3) * (width + gutter))),
            y: Math.max(
              -100_000,
              Math.min(100_000, top + Math.floor(added.length / 3) * (height + gutter)),
            ),
            width: isHtmlFile(file) ? width : 280,
            height: isHtmlFile(file) ? height : 240,
          });
          selection.push(id);
        }
      }
      store.edit([
        ...items.map((item) => {
          const latest =
            item.kind === "file" ? additions.find((file) => sameCanvasFile(item.file, file)) : null;
          return latest && item.kind === "file"
            ? { ...item, file: canvasFile(latest), ...(reveal ? { pinned: true } : {}) }
            : item;
        }),
        ...added,
      ]);
      if (reveal) {
        if (hasHtml && !point && !creating && selection.length === 1) {
          setReferenceFocus((value) => ({ id: selection[0], version: (value?.version ?? 0) + 1 }));
        }
        setSelection((current) => ({
          ...current,
          ids: current.creating ? [...new Set([...current.ids, ...selection])] : selection,
        }));
      }
      setError("");
    },
    [open, store, t, creating],
  );
  useEffect(() => {
    if (visible && !state.ready) return;
    // Only new artifacts can change the board. Subscribing the entire workspace
    // to every Chat delta also invalidates file previews and historical Markdown.
    const collect = () => {
      for (const item of stream.getSnapshot().state.items) {
        if (item.kind !== "artifact") continue;
        if (seenArtifacts.current.has(item.artifact.id)) continue;
        seenArtifacts.current.add(item.artifact.id);
        if (
          !visible ||
          !state.ready ||
          shared ||
          state.role !== "owner" ||
          state.document.settings?.autoCollect !== true ||
          stream.canvasWorkflow.getSnapshot().running
        )
          continue;
        void api
          .fileMeta(sessionId, { path: "", artifact: item.artifact.id })
          .then((file) => addFiles([file], false))
          .catch((error: unknown) =>
            setError(t("canvas.couldNotAddGeneratedResult", { 0: errorMessage(error) })),
          );
      }
    };
    collect();
    const unsubscribe = stream.subscribe(collect);
    return () => {
      unsubscribe();
    };
  }, [
    visible,
    state.ready,
    state.role,
    state.document.settings?.autoCollect,
    shared,
    stream,
    sessionId,
    addFiles,
    t,
  ]);
  const canvasOnly = shared && state.role !== "owner";
  const canvasFiles = useMemo(
    () =>
      canvasOnly
        ? state.document.items.flatMap((item) =>
            item.kind === "file" ? [{ itemId: item.id, file: item.file }] : [],
          )
        : undefined,
    [canvasOnly, state.document.items],
  );
  const imageCache = useMemo(
    () => (shared || !sessionId || state.role !== "owner" ? undefined : new ThumbnailCache()),
    [shared, sessionId, state.role],
  );
  useEffect(() => () => imageCache?.clear(), [imageCache]);
  const context = useMemo(
    () => ({
      sessionId,
      imageCache,
      reveal,
      visible,
      shared,
      open,
      close,
      fileDrop,
      addFile: (file: ManagedFile) =>
        addFiles([file]).catch((error: unknown) => setError(errorMessage(error))),
    }),
    [visible, shared, open, close, addFiles, sessionId, reveal, imageCache],
  );
  return (
    <CanvasContext value={context}>
      {split &&
        chatTarget &&
        createPortal(
          <Button
            aria-controls={chatId}
            aria-expanded={!chatCollapsed}
            aria-label={chatLabel}
            title={chatLabel}
            size="icon-sm"
            variant="ghost"
            className={cn(
              "[&_svg]:size-4",
              !chatCollapsed && "bg-sidebar-accent text-sidebar-accent-foreground",
            )}
            onClick={() => (chatCollapsed ? showChat() : setChatCollapsed(true))}
          >
            <MessageSquare />
          </Button>,
          chatTarget,
        )}
      <FileManagerProvider
        sessionId={sessionId}
        shared={shared}
        canvasOnly={canvasOnly}
        canvasFiles={canvasFiles}
      >
        <div
          ref={container}
          className="@container/canvas flex h-full min-h-0 min-w-0"
          style={{ "--chat-panel-width": `${panel.width}px` } as CSSProperties}
        >
          <div
            id={chatId}
            hidden={chatHidden}
            className={cn(
              "relative h-full min-h-0 min-w-0 flex-1",
              split && "w-[var(--chat-panel-width)] flex-none",
            )}
          >
            {children}
            {visible && !shared && !chatCollapsed && (
              <PanelResizeHandle
                label={t("canvas.resizeConversationAndCanvas")}
                controls={chatId}
                edge="right"
                width={panel.width}
                min={panel.min}
                max={panel.max}
                collapseAt={panel.min - collapseDistance}
                onChange={panel.change}
                onCommit={(width) => {
                  panel.commit(width);
                  if (width === 0) setChatCollapsed(true);
                }}
                onCancel={panel.cancel}
                onReset={panel.reset}
              />
            )}
          </div>
          {visited && (
            <div
              hidden={!visible}
              className={cn("h-full min-h-0 min-w-0 flex-1", !visible && "hidden")}
            >
              <CanvasPanel
                sessionId={sessionId}
                store={store}
                state={state}
                visible={visible}
                selected={selected}
                onSelect={setSelected}
                creating={creating}
                onCreatingChange={(creating) =>
                  setSelection((current) =>
                    current.creating === creating ? current : { ...current, creating },
                  )
                }
                referenceFocus={referenceFocus}
                onAddFiles={(files, point) => addFiles(files, true, point)}
                onClose={close}
                error={error}
                onError={setError}
                onUse={(items) => {
                  try {
                    const resources = canvasInputResources(
                      store.getSnapshot().document,
                      sessionId,
                      items,
                    );
                    if (!stream.attachResources(resources)) {
                      setError(
                        stream.getSnapshot().error ??
                          t("canvas.selectionExceedsTheMessageLimitOf64Resources"),
                      );
                      return;
                    }
                  } catch (failure) {
                    setError(errorMessage(failure));
                    return;
                  }
                  setError("");
                  if (!split || !window.matchMedia("(min-width: 1024px)").matches) close();
                  else if (chatCollapsed) showChat();
                }}
              />
            </div>
          )}
        </div>
      </FileManagerProvider>
    </CanvasContext>
  );
}

function CanvasContentIcon() {
  return (
    <PanelsTopLeft className="text-success" aria-hidden="true">
      <path d="M10 10h10v9a1 1 0 0 1-1 1h-9Z" fill="currentColor" fillOpacity={0.4} stroke="none" />
    </PanelsTopLeft>
  );
}

export function CanvasButton({ hasContent }: { hasContent?: boolean }) {
  const t = useMessages();

  const canvas = useCanvas();
  if (!canvas) return null;
  return (
    <PanelToggle
      icon={hasContent ? CanvasContentIcon : PanelsTopLeft}
      label={t("common.canvas")}
      description={
        hasContent === undefined ? undefined : t(hasContent ? "canvas.hasContent" : "canvas.empty")
      }
      className={canvas.visible ? "bg-success/10 text-success hover:bg-success/15" : undefined}
      open={canvas.visible}
      onClick={() => (canvas.visible ? canvas.close() : canvas.open())}
    />
  );
}
