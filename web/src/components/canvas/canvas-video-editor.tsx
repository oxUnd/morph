import {
  createDefaultDemuxerFactory,
  EditorProvider,
  exportVideo,
  Preview,
  type Project,
  useEditor,
  usePlaybackStore,
  useSelectionStore,
  useTracksStore,
} from "@elah/editor";
import tokens from "@elah/editor/styles/tokens.css?inline";
import previewCss from "@elah/editor/styles.css?inline";
import timelineCss from "@elah/timeline/styles.css?inline";
import { useQueryClient } from "@tanstack/react-query";
import {
  ArrowUpFromLine,
  Clapperboard,
  Download,
  FolderOpen,
  Loader2,
  Save,
  SlidersHorizontal,
  X,
} from "lucide-react";
import { useEffect, useLayoutEffect, useRef, useState } from "react";
import { Button } from "@/components/ui/button";
import { CloseButton } from "@/components/ui/close-button";
import { Input } from "@/components/ui/input";
import { Notice } from "@/components/ui/notice";
import { PanelHeader } from "@/components/ui/panel-header";
import { useSessionStreams } from "@/hooks/use-session-stream";
import { useMessages } from "@/i18n";
import { errorMessage } from "@/lib/api";
import { cutSuffix, publishCut } from "@/lib/canvas-cut";
import { downloadCanvas } from "@/lib/canvas-export";
import { CutMedia } from "@/lib/cut-media";
import { cutFps, saveCut } from "@/lib/cut-project";
import { assetLimit } from "@/lib/upload-queue";
import { cn } from "@/lib/utils";
import type { CutProps } from "./canvas-cut";
import { CutInspector, CutLibrary } from "./cut-panels";
import { CutMonitor, CutTimeline, type MediaDrag } from "./cut-timeline";

// The SDK ships its own utility classes and resets. Keep them out of Chat,
// canvas cards and the surrounding Morph controls.
const style =
  tokens +
  "@scope (.cut-sdk) {" +
  previewCss +
  timelineCss +
  `
  :scope.elah-root {
    --elah-bg:var(--background); --elah-bg-secondary:var(--muted);
    --elah-bg-panel:var(--card); --elah-bg-card:var(--card);
    --elah-bg-elevated:var(--accent); --elah-bg-highest:var(--border);
    --elah-text:var(--foreground); --elah-text-muted:var(--muted-foreground);
    --elah-border:var(--border); --elah-border-subtle:var(--border);
    --elah-accent:var(--primary); --elah-accent-text:var(--primary-foreground);
    --elah-playhead:var(--primary); --elah-tick-label:var(--muted-foreground);
    --elah-tick-color:var(--muted-foreground); --elah-font-ui:var(--font-sans);
    --elah-selection-border:var(--primary); --elah-selection-color:var(--primary);
    --elah-selection-handle:var(--card); --elah-popover-bg:var(--card);
    --elah-popover-accent-text:var(--primary-foreground);
    --elah-popover-border:var(--border); --elah-popover-shadow:var(--shadow-md);
    --elah-selection-glow:transparent; --elah-stage-border:transparent;
    --elah-stage-glow:none; --elah-preview-bg:transparent;
    --elah-clip-video-accent:var(--primary); --elah-clip-image-accent:var(--primary);
    --elah-clip-audio-accent:color-mix(in srgb,var(--primary) 30%,var(--card));
    --elah-clip-text-accent:color-mix(in srgb,var(--cut-caption) 25%,var(--card));
    --elah-clip-text-bottom:var(--cut-caption-bg);
    --elah-clip-audio-bottom:var(--cut-audio-bg);
    --elah-effect-waveform:var(--primary);
    --elah-effect-gloss:transparent; --elah-effect-inner-highlight:transparent;
    --elah-effect-inner-highlight-strong:transparent; --elah-effect-clip-shadow:none;
    --elah-menu-bg:var(--popover); --elah-menu-border:var(--border);
  }
  [data-clip-type="text"] { background:var(--cut-caption-bg); --elah-text-on-clip:var(--cut-caption); }
  [data-clip-type="audio"] { background:var(--cut-audio-bg); --elah-text-on-clip:var(--foreground); }
  [data-clip-id][data-selected="true"] { outline:1px solid var(--primary); }
  [data-cut-folded] { display:none !important; }
  .cut-label { background:var(--card); color:var(--muted-foreground); border-left:0 !important; }
  div:has(> .cut-label > .cut-original) { margin-bottom:64px; }
  .cut-lane { background-color:color-mix(in srgb,var(--card) 36%,var(--muted)); }
  .cut-label,.cut-lane { border-color:var(--border); }
}`;
const demuxer = createDefaultDemuxerFactory();
type Seed = { media: CutMedia; project: Project; name: string };
export default function VideoEditor(props: CutProps) {
  const t = useMessages();
  const [seed, setSeed] = useState<Seed>();
  const [error, setError] = useState("");
  const { request, store } = props;
  useEffect(() => {
    let live = true;
    const media = new CutMedia(store.sessionId);
    media
      .open(request)
      .then((result) => {
        if (live) setSeed({ ...result, media });
      })
      .catch((reason) => {
        if (live) setError(errorMessage(reason));
        media.dispose();
      });
    return () => {
      live = false;
      media.dispose();
    };
  }, [request, store]);
  if (!seed)
    return (
      <div className="flex gap-3 p-4 items-center text-sm">
        {!error && <Loader2 className="size-4 animate-spin" />}
        <span className="flex-1" role={error ? "alert" : "status"}>
          {error || t("cut.loading")}
        </span>
        <CloseButton aria-label={t("cut.close")} onClick={() => props.onClose()} />
      </div>
    );
  return (
    <EditorProvider fps={cutFps} stage={seed.project.stage}>
      <Workspace {...props} seed={seed} />
    </EditorProvider>
  );
}

function isTimelineShortcut(event: KeyboardEvent) {
  if (event.ctrlKey || event.metaKey) return ["z", "y", "v", "c"].includes(event.key.toLowerCase());
  return (
    ["Space", "ArrowLeft", "ArrowRight"].includes(event.code) ||
    ["Delete", "Backspace", "s"].includes(event.key)
  );
}

function Workspace({
  store,
  request,
  closeRef,
  onClose,
  seed,
  visible,
}: CutProps & { seed: Seed }) {
  const t = useMessages();
  const { engine } = useEditor();
  const { media } = seed;
  const client = useQueryClient();
  const session = store.sessionId;
  const stream = useSessionStreams().get(session);
  const card = useRef(request.card);
  const drag: MediaDrag = useRef(null);
  const recent = useRef<string>(undefined);
  const controller = useRef<AbortController | null>(null);
  const [name, setName] = useState(seed.name);
  const [saved, setSaved] = useState(
    request.card ? { name: seed.name, project: seed.project } : undefined,
  );
  const [project, setProject] = useState(seed.project);
  const [panel, setPanel] = useState<"media" | "properties" | null>(null);
  const [error, setError] = useState("");
  const [muted, setMuted] = useState(false);
  const [confirm, setConfirm] = useState(false);
  const [job, setJob] = useState<"saving" | "render" | "upload">();
  const [progress, setProgress] = useState(0);
  const [result, setResult] = useState<File>();
  const [published, setPublished] = useState(false);
  const total = useTracksStore((s) => s.totalFrames);
  const dirty = !saved || project !== saved.project || name !== saved.name;
  const valid = !!name.trim() && !job;
  const fileBase = Array.from(name.trim().replace(/[/\\\p{Cc}]/gu, "-"))
    .slice(0, 48)
    .join("");
  useLayoutEffect(() => {
    useSelectionStore.getState().clearSelection();
    useSelectionStore.getState().setActiveTrack(null);
    engine.loadProject(seed.project);
    const first = Object.values(seed.project.clips)
      .flat()
      .find((c) => c.type === "video" || c.type === "image");
    if (first) useSelectionStore.getState().selectClip(first.id);
    const sync = () => setProject(engine.getProject());
    engine.on("change", sync);
    return () => {
      engine.off("change", sync);
      controller.current?.abort();
      usePlaybackStore.getState().pause();
      useSelectionStore.getState().clearSelection();
    };
  }, [engine, seed]);
  useLayoutEffect(() => {
    if (!visible) {
      usePlaybackStore.getState().pause();
      return;
    }
    // Elah listens on window. Let other panes and the browser handle their
    // own shortcuts, without also invoking timeline commands.
    const keyboard = (event: KeyboardEvent) => {
      if (
        !(event.target instanceof Element && event.target.closest("[data-cut-editor]")) ||
        event.isComposing
      ) {
        if (isTimelineShortcut(event)) event.stopPropagation();
        return;
      }
      if ((event.metaKey || event.ctrlKey) && event.key.toLowerCase() === "s") {
        event.preventDefault();
        event.stopPropagation();
        if (!confirm && dirty) void save();
        return;
      }
      if (
        job ||
        confirm ||
        (event.target instanceof HTMLElement &&
          event.target.closest("input,textarea,select,[contenteditable=true]"))
      ) {
        if (event.key !== "Escape") event.stopPropagation();
      }
    };
    document.addEventListener("keydown", keyboard);
    closeRef.current = () => {
      if (job) return;
      usePlaybackStore.getState().pause();
      if (dirty) setConfirm(!confirm);
      else onClose(recent.current);
    };
    return () => {
      closeRef.current = null;
      document.removeEventListener("keydown", keyboard);
    };
  });
  useEffect(() => {
    if (!dirty && !job) return;
    const guard = (e: BeforeUnloadEvent) => {
      e.preventDefault();
      e.returnValue = true;
    };
    window.addEventListener("beforeunload", guard);
    return () => window.removeEventListener("beforeunload", guard);
  }, [dirty, job]);
  async function upload(file: File) {
    if (file.size > assetLimit(file))
      throw new Error(
        t(
          file.type.startsWith("video/")
            ? "manager.videoLimit"
            : "canvas.uploadsAreLimitedTo64MiBPerFile",
        ),
      );
    const uploaded = await stream.uploads.asset(session, "canvas", file);
    void client.invalidateQueries({ queryKey: ["session-files", session] });
    return uploaded;
  }
  async function publish(file: File, saveProject: boolean) {
    const uploaded = await upload(file);
    const state = store.getSnapshot();
    if (!state.ready || state.role !== "owner" || state.conflicts.length)
      throw new Error(t("cut.conflict"));
    const doc = state.document;
    const previous = saveProject ? card.current : undefined;
    const next = publishCut(doc, uploaded, saveProject ? name.trim() : file.name, previous);
    store.edit(
      previous ? doc.items.map((i) => (i.id === previous.id ? next : i)) : [...doc.items, next],
    );
    if (saveProject) card.current = next;
    recent.current = next.id;
    await store.flush();
    if (store.getSnapshot().dirty && !store.getSnapshot().error) await store.flush();
    const after = store.getSnapshot();
    if (
      after.error ||
      after.conflicts.length ||
      after.offline ||
      after.dirty ||
      !after.document.items.some(
        (i) => i.kind === "file" && i.id === next.id && i.file.path === next.file.path,
      )
    )
      throw new Error(after.error || t("cut.conflict"));
  }
  async function save() {
    if (!valid) return;
    usePlaybackStore.getState().pause();
    setConfirm(false);
    setError("");
    const snapshot = engine.getProject();
    setJob("saving");
    try {
      const json = saveCut(name, snapshot, media.assets);
      await publish(new File([json], fileBase + cutSuffix, { type: "application/json" }), true);
      setSaved({ name, project: snapshot });
    } catch (error) {
      setError(errorMessage(error));
    } finally {
      setJob(undefined);
    }
  }
  async function render() {
    if (!valid || !total) return;
    usePlaybackStore.getState().pause();
    setJob("render");
    setProgress(0);
    setError("");
    setResult(undefined);
    setPublished(false);
    const abort = new AbortController();
    controller.current = abort;
    try {
      const notices = new Set<string>();
      const video = await exportVideo(engine.getProject(), {
        signal: abort.signal,
        container: "mp4",
        videoCodec: "avc",
        audioCodec: "aac",
        sources: Object.fromEntries(media.assets.map((a) => [a.src, a.blob])),
        onProgress: ({ frame, totalFrames }) =>
          setProgress(Math.round((100 * frame) / totalFrames)),
        onAudioIssue: (message) => notices.add(message),
        onWarning: (message) => notices.add(message),
      });
      abort.signal.throwIfAborted();
      const file = new File([video], `${fileBase}.mp4`, { type: "video/mp4" });
      setResult(file);
      setJob("upload");
      await publish(file, false);
      setPublished(true);
      setError([...notices].join(" "));
    } catch (error) {
      if (!abort.signal.aborted) setError(`${t("cut.exportFailed")} ${errorMessage(error)}`);
    } finally {
      controller.current = null;
      setJob(undefined);
    }
  }
  return (
    <div className="cut-workspace flex min-h-0 flex-1 flex-col bg-card">
      <style>{style}</style>
      <PanelHeader className="gap-1 bg-background px-2 @min-[560px]/editor:gap-2 @min-[560px]/editor:px-4">
        <Clapperboard className="hidden size-5 shrink-0 text-primary @min-[400px]/editor:block" />
        <h2 className="sr-only">{t("cut.title")}</h2>
        <Input
          density="inline"
          className="w-0 max-w-64 flex-1 truncate rounded px-1 py-1 text-sm font-semibold hover:bg-muted focus:bg-card"
          maxLength={120}
          disabled={!!job}
          aria-label={t("cut.name")}
          value={name}
          onChange={(e) => setName(e.target.value)}
        />
        <span
          role="status"
          className="hidden shrink-0 text-xs text-muted-foreground @min-[580px]/editor:block"
        >
          {job === "saving" ? t("cut.saving") : dirty ? t("cut.dirty") : t("common.saved")}
        </span>
        <div className="ml-auto" />
        {result && !job && (
          <Button
            size="icon-sm"
            variant="ghost"
            title={t("cut.download")}
            aria-label={t("cut.download")}
            onClick={() => downloadCanvas(result, result.name)}
          >
            <Download />
          </Button>
        )}
        <Button
          size="sm"
          variant="outline"
          disabled={!valid || !dirty}
          onClick={() => void save()}
          aria-label={t("cut.save")}
        >
          <Save />
          <span className="hidden @min-[560px]/editor:inline">{t("cut.save")}</span>
        </Button>
        {job === "render" ? (
          <Button variant="secondary" size="sm" onClick={() => controller.current?.abort()}>
            <X />
            {t("cut.stop")} {progress}%
          </Button>
        ) : (
          <Button
            size="sm"
            aria-label={t(job === "upload" ? "cut.publishing" : "cut.export")}
            disabled={!valid || !total}
            onClick={() => void render()}
          >
            {job === "upload" ? <Loader2 className="animate-spin" /> : <ArrowUpFromLine />}
            <span className="hidden @min-[390px]/editor:inline">
              {t(job === "upload" ? "cut.publishing" : "cut.export")}
            </span>
          </Button>
        )}
        <CloseButton
          data-close-editor=""
          size="icon"
          title={t("cut.return")}
          disabled={!!job}
          aria-label={t("cut.close")}
          onClick={() => closeRef.current?.()}
        />
      </PanelHeader>
      {confirm && (
        <Notice tone="warning" className="flex gap-2 items-center">
          <span className="flex-1">{t("cut.leave")}</span>
          <Button variant="ghost" size="compact" onClick={() => setConfirm(false)}>
            {t("cut.stay")}
          </Button>
          <Button variant="destructive" size="compact" onClick={() => onClose(recent.current)}>
            {t("cut.discard")}
          </Button>
        </Notice>
      )}
      {error && (
        <Notice className="flex items-center gap-2">
          <span className="flex-1">{error}</span>
          <CloseButton
            size="icon-xs"
            aria-label={t("common.dismiss")}
            onClick={() => setError("")}
          />
        </Notice>
      )}
      {result && published && !job && !error && (
        <div role="status" className="flex items-center gap-2 bg-muted px-4 py-1 text-xs">
          <span className="flex-1">{t("cut.exported", { 0: result.name })}</span>
          <CloseButton
            size="icon-xs"
            aria-label={t("common.dismiss")}
            onClick={() => setResult(undefined)}
          />
        </div>
      )}
      <div className="flex min-h-0 flex-1 flex-col" inert={!!job || confirm}>
        <div className="flex gap-2 border-b px-2 py-1 @min-[730px]/editor:hidden">
          <Button
            size="xs"
            variant={panel === "media" ? "secondary" : "ghost"}
            onClick={() => setPanel(panel === "media" ? null : "media")}
          >
            <FolderOpen />
            {t("cut.library")}
          </Button>
          <Button
            size="xs"
            variant={panel === "properties" ? "secondary" : "ghost"}
            onClick={() => setPanel(panel === "properties" ? null : "properties")}
          >
            <SlidersHorizontal />
            {t("cut.properties")}
          </Button>
        </div>
        <div className="relative flex min-h-0 flex-1">
          <aside
            className={cn(
              "absolute inset-y-0 left-0 z-10 w-60 min-w-0 flex-col overflow-hidden border-r bg-card @min-[520px]/editor:static @min-[730px]/editor:flex @min-[730px]/editor:w-[clamp(13.25rem,26cqw,29rem)]",
              panel === "media" ? "flex" : "hidden",
            )}
          >
            <CutLibrary
              onInspect={() => setPanel("properties")}
              drag={drag}
              session={session}
              media={media}
              library={request.library}
              upload={upload}
              report={setError}
            />
          </aside>
          <CutMonitor muted={muted} onMute={() => setMuted(!muted)}>
            {visible && <Preview demuxerFactory={demuxer} enableAudio={!muted} />}
          </CutMonitor>
          <aside
            className={cn(
              "absolute inset-y-0 right-0 z-10 w-60 min-w-0 flex-col overflow-hidden border-l bg-card @min-[520px]/editor:static @min-[730px]/editor:flex @min-[730px]/editor:w-[clamp(13.75rem,23cqw,25rem)]",
              panel === "properties" ? "flex" : "hidden",
            )}
          >
            <CutInspector media={media} />
          </aside>
        </div>
        {visible && <CutTimeline drag={drag} onInspect={() => setPanel("properties")} />}
      </div>
    </div>
  );
}
