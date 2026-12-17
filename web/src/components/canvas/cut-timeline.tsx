import {
  type Clip,
  DEFAULT_TEXT_TRANSFORM,
  splitClipAtPlayhead,
  type Track,
  ZOOM_MAX,
  ZOOM_MIN,
} from "@elah/core";
import {
  Timeline,
  type TimelineRef,
  useEditor,
  usePlaybackStore,
  useSelectionStore,
  useTracksStore,
} from "@elah/editor";
import {
  Captions,
  CaptionsOff,
  Focus,
  Layers,
  Magnet,
  Maximize2,
  Minimize2,
  Minus,
  Monitor,
  Music2,
  Pause,
  Play,
  Plus,
  Redo2,
  Scissors,
  Smartphone,
  StepBack,
  StepForward,
  Trash2,
  Undo2,
  Video,
  Volume2,
  VolumeX,
} from "lucide-react";
import {
  type DragEvent,
  type ReactNode,
  type RefObject,
  useEffect,
  useLayoutEffect,
  useRef,
  useState,
} from "react";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { useMessages } from "@/i18n";
import { cutFps, cutRatio, endOf, freeStart } from "@/lib/cut-project";

import { CutSoundtrack } from "./cut-soundtrack";

const playback = usePlaybackStore.getState;
const selection = useSelectionStore.getState;
export function selectPart(part: Clip) {
  playback().pause();
  playback().setCurrentFrame(part.startFrame);
  selection().selectClip(part.id);
  selection().setActiveTrack(part.trackId);
}

export function timecode(frame: number) {
  return [Math.floor(frame / (60 * cutFps)), Math.floor(frame / cutFps) % 60, frame % cutFps]
    .map((n) => String(n).padStart(2, "0"))
    .join(":");
}
export function CutMonitor({
  children,
  muted,
  onMute,
}: {
  children: ReactNode;
  muted: boolean;
  onMute: () => void;
}) {
  const t = useMessages();
  const root = useRef<HTMLDivElement>(null);
  const stage = useTracksStore((s) => s.stage);
  const [fullscreen, setFullscreen] = useState(false);
  const { engine } = useEditor();
  // The SDK mounts the resize/crop switch only when a layer is selected.
  useLayoutEffect(() => {
    const stage = root.current?.querySelector(".cut-sdk");
    if (!stage) return;
    const translate = () => {
      for (const button of stage.querySelectorAll<HTMLButtonElement>(
        'button[title="Resize"], button[title="Crop"]',
      )) {
        const label = t(button.title === "Crop" ? "common.crop" : "cut.scale");
        button.title = label;
        if (button.lastChild?.nodeType === Node.TEXT_NODE) button.lastChild.textContent = label;
      }
    };
    translate();
    const observer = new MutationObserver(translate);
    observer.observe(stage, { subtree: true, childList: true });
    return () => observer.disconnect();
  }, [t]);
  const subtitles = useTracksStore((s) => s.tracks.find((tr) => tr.kind === "elements"));
  useEffect(() => {
    const changed = () => setFullscreen(document.fullscreenElement === root.current);
    document.addEventListener("fullscreenchange", changed);
    return () => document.removeEventListener("fullscreenchange", changed);
  }, []);
  return (
    <div
      ref={root}
      className="@container/monitor flex min-w-0 flex-1 flex-col bg-[var(--cut-monitor)]"
    >
      <div className="flex h-12 shrink-0 items-center gap-1 px-3 text-sm">
        <strong className="hidden font-semibold @min-[260px]/monitor:inline">
          {t("cut.preview")}
        </strong>
        <span
          className="mr-auto flex items-center gap-1 px-1 text-xs text-muted-foreground"
          title={`${stage.width} × ${stage.height}`}
        >
          {stage.height > stage.width ? (
            <Smartphone className="size-3.5" />
          ) : (
            <Monitor className="size-3.5" />
          )}
          {cutRatio(stage)}
        </span>
        {subtitles && (
          <Button
            variant="ghost"
            size="icon-sm"
            aria-label={t(subtitles.disabled ? "cut.showSubtitles" : "cut.hideSubtitles")}
            title={t(subtitles.disabled ? "cut.showSubtitles" : "cut.hideSubtitles")}
            disabled={subtitles.locked}
            onClick={() => engine.updateTrack(subtitles.id, { disabled: !subtitles.disabled })}
          >
            {subtitles.disabled ? <CaptionsOff /> : <Captions />}
          </Button>
        )}
        {document.fullscreenEnabled && (
          <Button
            variant="ghost"
            size="icon-sm"
            aria-label={t(fullscreen ? "cut.exitFull" : "cut.full")}
            title={t(fullscreen ? "cut.exitFull" : "cut.full")}
            onClick={() => {
              const change = fullscreen
                ? document.exitFullscreen()
                : root.current?.requestFullscreen();
              void change?.catch(() => setFullscreen(document.fullscreenElement === root.current));
            }}
          >
            {fullscreen ? <Minimize2 /> : <Maximize2 />}
          </Button>
        )}
      </div>
      <div className="mx-3 grid min-h-0 flex-1 place-items-center [container-type:size]">
        <div
          className="cut-sdk elah-root relative overflow-hidden rounded shadow-md"
          style={{
            width: `min(100cqw, ${(100 * stage.width) / stage.height}cqh)`,
            aspectRatio: `${stage.width} / ${stage.height}`,
          }}
        >
          {children}
        </div>
      </div>
      <CutTransport muted={muted} onMute={onMute} />
    </div>
  );
}

function CutTransport({ muted, onMute }: { muted: boolean; onMute: () => void }) {
  const t = useMessages();
  const frame = usePlaybackStore((s) => s.currentFrame);
  const playing = usePlaybackStore((s) => s.isPlaying);
  const total = useTracksStore((s) => s.totalFrames);
  function step(by: number) {
    playback().pause();
    playback().setCurrentFrame(Math.max(0, Math.min(total - 1, frame + by)));
  }
  return (
    <div className="grid shrink-0 grid-cols-[1fr_auto_1fr] items-center gap-1 px-2 py-2.5 @min-[350px]/monitor:px-4">
      <span className="font-mono text-caption tabular-nums @min-[420px]/monitor:text-xs">
        {timecode(frame)}
        <span className="hidden text-muted-foreground @min-[385px]/monitor:inline">
          {" "}
          / {timecode(total)}
        </span>
      </span>
      <div className="flex items-center justify-center gap-1">
        <Button
          size="icon-compact"
          variant="ghost"
          aria-label={t("cut.previous")}
          title={t("cut.previous")}
          onClick={() => step(-1)}
        >
          <StepBack />
        </Button>
        <Button
          size="icon-sm"
          className="rounded-full"
          disabled={!total}
          aria-label={t(playing ? "cut.pause" : "cut.play")}
          title={t(playing ? "cut.pause" : "cut.play")}
          onClick={() => {
            if (!playing && frame >= total - 1) playback().setCurrentFrame(0);
            playback().togglePlayPause();
          }}
        >
          {playing ? <Pause className="fill-current" /> : <Play className="fill-current" />}
        </Button>
        <Button
          size="icon-compact"
          variant="ghost"
          aria-label={t("cut.next")}
          title={t("cut.next")}
          onClick={() => step(1)}
        >
          <StepForward />
        </Button>
      </div>
      <Button
        variant="ghost"
        size="icon-compact"
        className="justify-self-end text-muted-foreground"
        title={t(muted ? "cut.unmutePreview" : "cut.mutePreview")}
        aria-label={t(muted ? "cut.unmutePreview" : "cut.mutePreview")}
        onClick={onMute}
      >
        {muted ? <VolumeX /> : <Volume2 />}
      </Button>
    </div>
  );
}

function TimelineZoom({ timeline }: { timeline: RefObject<TimelineRef | null> }) {
  const t = useMessages();
  const zoom = usePlaybackStore((s) => s.zoom);
  return (
    <Input
      type="range"
      className="hidden w-20 @min-[825px]/editor:block"
      aria-label={t("cut.zoom")}
      min={Math.log(ZOOM_MIN)}
      max={Math.log(ZOOM_MAX)}
      step="any"
      value={Math.log(zoom)}
      onChange={(e) => timeline.current?.zoomAtAnchor(Math.exp(e.target.valueAsNumber))}
    />
  );
}

function TimelineDivider({
  height,
  setHeight,
}: {
  height: number;
  setHeight: (n: number) => void;
}) {
  const t = useMessages();

  function resize(value: number) {
    setHeight(Math.min(65, Math.max(25, Math.round(value))));
  }
  return (
    // biome-ignore lint/a11y/useSemanticElements: interactive splitter with a drag handle.
    <div
      className="group relative z-10 -mt-1.5 flex h-3 shrink-0 cursor-ns-resize touch-none items-center justify-center outline-offset-[-2px] before:absolute before:inset-x-0 before:border-t before:border-border"
      role="separator"
      tabIndex={0}
      aria-label={t("cut.resize")}
      aria-valuemin={25}
      aria-valuemax={65}
      aria-valuenow={height}
      aria-orientation="horizontal"
      onPointerDown={(e) => {
        if (e.button === 0) e.currentTarget.setPointerCapture(e.pointerId);
      }}
      onPointerMove={(e) => {
        if (!e.currentTarget.hasPointerCapture(e.pointerId)) return;
        const bounds = e.currentTarget.parentElement?.getBoundingClientRect();
        if (bounds) resize((100 * (bounds.bottom - e.clientY)) / bounds.height);
      }}
      onKeyDown={(e) => {
        if (e.key === "Enter") resize(40);
        else if (e.key === "ArrowDown") resize(height - 5);
        else if (e.key === "ArrowUp") resize(height + 5);
        else return;
        e.stopPropagation();
        e.preventDefault();
      }}
      onDoubleClick={() => resize(40)}
    >
      <span className="z-10 h-1 w-10 rounded-full bg-border group-hover:bg-primary" />
    </div>
  );
}

function Split({ part }: { part?: Clip }) {
  const t = useMessages();
  const { engine } = useEditor();
  const enabled = usePlaybackStore(
    (s) =>
      !!part && !s.isPlaying && part.startFrame < s.currentFrame && s.currentFrame < endOf(part),
  );
  return (
    <Button
      size="compact"
      variant="ghost"
      disabled={!enabled}
      title={t("cut.splitHint")}
      onClick={() => {
        const result = splitClipAtPlayhead(engine);
        if (result.ok) selection().selectClip(result.data.rightId);
      }}
    >
      <Scissors />
      {t("cut.split")}
    </Button>
  );
}

export type MediaDrag = RefObject<{
  kind: "video" | "audio";
  insert: (track: string, frame: number) => void;
} | null>;
export function CutTimeline({ onInspect, drag }: { onInspect: () => void; drag: MediaDrag }) {
  const t = useMessages();
  const { engine } = useEditor();
  const timeline = useRef<TimelineRef>(null);
  const [height, setHeight] = useState(40);
  const [allTracks, setAllTracks] = useState(false);
  const activeTrack = useSelectionStore((s) => s.activeTrackId);
  const undo = useTracksStore((s) => s.canUndo);
  const redo = useTracksStore((s) => s.canRedo);
  const tracks = useTracksStore((s) => s.tracks);
  const clips = useTracksStore((s) => s.clips);
  const ids = useSelectionStore((s) => s.selectedClipIds);
  const snap = usePlaybackStore((s) => s.snapEnabled);
  const container = useRef<HTMLDivElement>(null);
  const main = tracks.find((tr) => tr.kind === "video");
  const originals = main ? (clips[main.id]?.filter((c) => c.embeddedAudio) ?? []) : [];
  const hasSoundtrack = originals.length > 0;
  // Keep the first lane of each kind and every populated or targeted lane.
  // Folding never mutates the saved project, ordering or undo history.
  useLayoutEffect(() => {
    const lanes = container.current?.querySelectorAll<HTMLElement>("[data-elah-lane]");
    if (!lanes) return;
    const seen = new Set<Track["kind"]>();
    if (hasSoundtrack) seen.add("audio");
    for (const lane of lanes) {
      const tr = tracks.find((track) => track.id === lane.dataset.trackId);
      if (!tr) continue;
      const fold =
        !allTracks && seen.has(tr.kind) && !clips[tr.id]?.length && tr.id !== activeTrack;
      lane.parentElement?.toggleAttribute("data-cut-folded", fold);
      seen.add(tr.kind);
    }
  }, [allTracks, activeTrack, tracks, clips, hasSoundtrack]);
  // Elah 1.0 exposes track control names only through its DOM.
  useLayoutEffect(() => {
    if (!container.current || !tracks.length) return;
    const labels = new Map([
      ["Hide track", t("cut.hideTrack")],
      ["Show track", t("cut.showTrack")],
      ["Lock track", t("cut.lock")],
      ["Unlock track", t("cut.unlock")],
      ["Mute track", t("cut.mute")],
      ["Unmute track", t("cut.unmute")],
      ["Delete track", t("cut.deleteTrack")],
      ["Add transition", t("cut.transition")],
    ]);
    for (const button of container.current.querySelectorAll<HTMLElement>("[title]")) {
      const label = labels.get(button.title);
      if (!label) continue;
      button.title = label;
      if (button.hasAttribute("aria-label")) button.setAttribute("aria-label", label);
    }
  }, [tracks, t]);
  // Accept only this editor's own media. A browser drop must never supply
  // arbitrary URLs or bypass the session file service.
  function onDrag(event: DragEvent<HTMLDivElement>) {
    event.stopPropagation();
    event.preventDefault();
    const lane = (event.target as Element).closest<HTMLElement>("[data-elah-lane]");
    const track = lane?.dataset.trackId && engine.getTrack(lane.dataset.trackId);
    if (
      !drag.current ||
      !track ||
      !lane ||
      track.locked ||
      track.disabled ||
      track.kind !== drag.current.kind
    ) {
      event.dataTransfer.dropEffect = "none";
      return;
    }
    event.dataTransfer.dropEffect = "copy";
    if (event.type !== "drop") return;
    const { zoom, currentFrame } = playback();
    const raw = Math.max(0, Math.round((event.clientX - lane.getBoundingClientRect().left) / zoom));
    const points = [
      0,
      currentFrame,
      ...Object.values(engine.getProject().clips).flatMap((list) =>
        list.flatMap((part) => [part.startFrame, endOf(part)]),
      ),
    ];
    const nearest = points.reduce((a, b) => (Math.abs(a - raw) < Math.abs(b - raw) ? a : b));
    drag.current.insert(track.id, snap && Math.abs(nearest - raw) * zoom <= 8 ? nearest : raw);
    drag.current = null;
  }
  const parts = tracks.flatMap((track) =>
    track.locked ? [] : (clips[track.id]?.filter((c) => ids.has(c.id) && !c.locked) ?? []),
  );
  useEffect(() => {
    const raf = requestAnimationFrame(() => timeline.current?.fitToWindow());
    return () => cancelAnimationFrame(raf);
  }, []);
  function addTrack(kind: Track["kind"]) {
    setAllTracks(true);
    const label = t(
      kind === "audio" ? "cut.audioTrack" : kind === "video" ? "cut.videoTrack" : "cut.subtitles",
    );
    const count = tracks.filter((track) => track.kind === kind).length;
    const track = engine.addTrack(kind, { name: `${label} ${count + 1}`, height: 42 });
    selection().setActiveTrack(track.id);
    requestAnimationFrame(() =>
      container.current
        ?.querySelector(`[data-track-id="${track.id}"]`)
        ?.scrollIntoView({ block: "nearest" }),
    );
    return track;
  }
  function addCaption() {
    const start = playback().currentFrame;
    const content = t("cut.caption");
    engine.batch(() => {
      const target =
        tracks.find((track) => track.kind === "elements" && !track.locked && !track.disabled) ??
        addTrack("elements");
      const list = engine.getClipsOnTrack(target.id);
      const startFrame = freeStart(list, start, 1);
      const next = list.filter((c) => c.startFrame > startFrame).map((c) => c.startFrame);
      const remaining = engine.getTotalFrames() - startFrame;
      const durationFrames = Math.min(
        2 * cutFps,
        remaining > 0 ? remaining : Infinity,
        Math.min(...next) - startFrame,
      );
      const { width, height } = engine.getProject().stage;
      const fontSize = Math.max(12, Math.round(Math.min(width, height) * 0.055));
      const part = engine.addClip({
        type: "text",
        trackId: target.id,
        startFrame,
        durationFrames,
        name: content,
        text: {
          content,
          fontSize,
          color: "#ffffff",
          textAlign: "center",
        },
        transform: { ...DEFAULT_TEXT_TRANSFORM, y: 0.82 },
      });
      engine.updateClip(part.id, target.id, {
        textOutline: { color: "#141414", width: Math.max(1, fontSize / 18) },
      });
      selectPart(part);
    });
    onInspect();
  }
  return (
    <>
      <TimelineDivider height={height} setHeight={setHeight} />
      <div
        className="flex min-h-0 shrink-0 flex-col bg-card"
        style={{ height: `clamp(140px, ${height}%, max(140px, 100% - 175px))` }}
      >
        <div className="flex shrink-0 items-center gap-1 overflow-x-auto px-3 pb-2 pt-1">
          <Button
            size="icon-compact"
            variant="ghost"
            disabled={!undo}
            aria-label={t("common.undo")}
            title={t("common.undo")}
            onClick={() => engine.undo()}
          >
            <Undo2 />
          </Button>
          <Button
            size="icon-compact"
            variant="ghost"
            disabled={!redo}
            aria-label={t("common.redo")}
            title={t("common.redo")}
            onClick={() => engine.redo()}
          >
            <Redo2 />
          </Button>
          <span className="mx-1 h-4 border-l" />
          <Split part={ids.size === 1 ? parts[0] : undefined} />
          <Button
            size="icon-compact"
            variant="ghost"
            disabled={!parts.length}
            aria-label={t("common.delete")}
            title={t("common.delete")}
            onClick={() => {
              engine.batch(() => {
                for (const part of parts) engine.removeClip(part.id, part.trackId);
              });
              selection().clearSelection();
            }}
          >
            <Trash2 />
          </Button>
          <Button
            size="compact"
            variant="ghost"
            aria-label={t("cut.addCaption")}
            title={t("cut.addCaption")}
            onClick={addCaption}
          >
            <Captions />
            <span className="hidden @min-[700px]/editor:inline">{t("cut.addCaption")}</span>
          </Button>
          <Button
            size="compact"
            variant="ghost"
            aria-label={t("cut.addVideo")}
            title={t("cut.addVideo")}
            onClick={() => addTrack("video")}
          >
            <Video />
            <span className="hidden @min-[700px]/editor:inline">{t("cut.addVideo")}</span>
          </Button>
          <Button
            size="compact"
            variant="ghost"
            aria-label={t("cut.addAudio")}
            title={t("cut.addAudio")}
            onClick={() => addTrack("audio")}
          >
            <Music2 />
            <span className="hidden @min-[700px]/editor:inline">{t("cut.addAudio")}</span>
          </Button>
          <Button
            size="icon-compact"
            variant={allTracks ? "secondary" : "ghost"}
            aria-label={t(allTracks ? "cut.fold" : "cut.expand")}
            title={t(allTracks ? "cut.fold" : "cut.expand")}
            aria-pressed={allTracks}
            onClick={() => setAllTracks(!allTracks)}
          >
            <Layers />
          </Button>
          <div className="flex-1" />
          <Button
            size="compact"
            variant={snap ? "secondary" : "ghost"}
            aria-label={t("cut.snap")}
            title={t("cut.snap")}
            aria-pressed={snap}
            onClick={() => playback().toggleSnap()}
          >
            <Magnet />
            <span className="hidden @min-[700px]/editor:inline">{t("cut.snap")}</span>
          </Button>
          <Button
            size="icon-compact"
            variant="ghost"
            title={t("cut.zoomOut")}
            aria-label={t("cut.zoomOut")}
            onClick={() => timeline.current?.zoomAtAnchor(playback().zoom / 1.4)}
          >
            <Minus />
          </Button>
          <TimelineZoom timeline={timeline} />
          <Button
            size="icon-compact"
            variant="ghost"
            title={t("cut.zoomIn")}
            aria-label={t("cut.zoomIn")}
            onClick={() => timeline.current?.zoomAtAnchor(playback().zoom * 1.4)}
          >
            <Plus />
          </Button>
          <Button
            size="icon-compact"
            variant="ghost"
            title={t("cut.fit")}
            aria-label={t("cut.fit")}
            onClick={() => timeline.current?.fitToWindow()}
          >
            <Focus />
          </Button>
        </div>
        <div
          ref={container}
          className="cut-sdk elah-root min-h-0 flex-1"
          onDragOverCapture={onDrag}
          onDropCapture={onDrag}
          onContextMenuCapture={(event) => {
            const part = (event.target as Element).closest<HTMLElement>("[data-clip-id]")?.dataset
              .clipId;
            if (!part) return;
            event.stopPropagation();
            event.preventDefault();
            selection().selectClip(part);
            onInspect();
          }}
        >
          {main && hasSoundtrack && (
            <CutSoundtrack
              container={container}
              track={main}
              parts={originals}
              select={selectPart}
            />
          )}
          <Timeline
            ref={timeline}
            fps={cutFps}
            sidebarWidth={155}
            classNames={{ trackLabel: "cut-label", lane: "cut-lane" }}
            style={{ height: "100%" }}
          />
        </div>
      </div>
    </>
  );
}
