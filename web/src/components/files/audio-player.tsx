import { Loader2, Pause, Play, Volume2, VolumeX } from "lucide-react";
import { type CSSProperties, type ReactNode, useRef, useState } from "react";
import { Button } from "@/components/ui/button";
import type { MediaInfo } from "@/lib/files";
import { audioFormat } from "@/lib/media-info";

function clock(seconds: number) {
  if (!Number.isFinite(seconds) || seconds < 0) return "—:—";
  const value = Math.floor(seconds);
  const minutes = Math.floor(value / 60);
  return `${minutes}:${String(value % 60).padStart(2, "0")}`;
}

export function AudioPlayer({
  name,
  url,
  onInfo,
  preload = "none",
  duration: knownDuration,
  title = name,
  metadata,
  actions,
}: {
  name: string;
  url: string;
  onInfo?: (info: MediaInfo) => void;
  preload?: "none" | "metadata";
  duration?: number;
  title?: string;
  metadata?: ReactNode;
  actions?: ReactNode;
}) {
  const player = useRef<HTMLAudioElement>(null);
  const request = useRef(0);
  const pendingSeek = useRef<number | null>(null);
  const [failedUrl, setFailedUrl] = useState("");
  const [playing, setPlaying] = useState(false);
  const [waiting, setWaiting] = useState(false);
  const [position, setPosition] = useState(0);
  const [loadedDuration, setLoadedDuration] = useState(0);
  const [muted, setMuted] = useState(false);
  const [speed, setSpeed] = useState(1);
  const duration =
    loadedDuration ||
    (knownDuration && Number.isFinite(knownDuration) && knownDuration > 0 ? knownDuration : 0);
  const progress = duration ? Math.min(100, (position * 100) / duration) : 0;
  async function toggle() {
    const audio = player.current;
    if (!audio) return;
    const turn = ++request.current;
    if (!audio.paused) {
      audio.pause();
      setWaiting(false);
      return;
    }
    setFailedUrl("");
    setWaiting(true);
    try {
      await audio.play();
    } catch {
      if (request.current === turn) setFailedUrl(url);
    } finally {
      if (request.current === turn) setWaiting(false);
    }
  }
  function seek(value: number) {
    const audio = player.current;
    if (!audio || !duration) return;
    const next = Math.max(0, Math.min(duration, value));
    setPosition(next);
    if (audio.readyState >= 1) audio.currentTime = next;
    else {
      pendingSeek.current = next;
      audio.preload = "metadata";
      audio.load();
    }
  }
  return (
    <span className="block min-w-0">
      {/* biome-ignore lint/a11y/useMediaCaption: generated audio does not ship captions */}
      <audio
        ref={player}
        aria-label={name}
        src={url}
        preload={preload}
        className="hidden"
        onPlay={() => setPlaying(true)}
        onPlaying={() => {
          setPlaying(true);
          setWaiting(false);
        }}
        onPause={() => setPlaying(false)}
        onEnded={() => {
          setPlaying(false);
          setWaiting(false);
        }}
        onWaiting={() => setWaiting(true)}
        onCanPlay={() => setWaiting(false)}
        onTimeUpdate={(event) => setPosition(event.currentTarget.currentTime)}
        onVolumeChange={(event) => setMuted(event.currentTarget.muted)}
        onError={() => {
          setFailedUrl(url);
          setWaiting(false);
          setPlaying(false);
        }}
        onLoadedMetadata={(event) => {
          const audio = event.currentTarget;
          if (Number.isFinite(audio.duration) && audio.duration > 0) {
            setLoadedDuration(audio.duration);
            onInfo?.({ duration_seconds: audio.duration });
            if (pendingSeek.current !== null) {
              audio.currentTime = Math.min(audio.duration, pendingSeek.current);
              pendingSeek.current = null;
            }
          }
        }}
      />
      <span className="flex min-w-0 items-start gap-3">
        <Button
          type="button"
          size="icon"
          className="mt-1 size-10 shrink-0 rounded-full shadow-none"
          aria-label={`${playing ? "Pause" : "Play"} ${name}`}
          onClick={() => void toggle()}
        >
          {waiting ? (
            <Loader2 className="size-4 animate-spin motion-reduce:animate-none" />
          ) : playing ? (
            <Pause className="size-4" fill="currentColor" />
          ) : (
            <Play className="ml-0.5 size-4" fill="currentColor" />
          )}
        </Button>
        <span className="block min-w-0 flex-1">
          <span className="flex min-w-0 items-center gap-2">
            <span className="min-w-0 flex-1 truncate text-sm font-medium leading-6" title={name}>
              {title}
            </span>
            {actions}
          </span>
          {metadata && (
            <span className="block truncate text-xs leading-5 text-muted-foreground">
              {metadata}
            </span>
          )}
          <input
            type="range"
            min={0}
            max={duration || 1}
            step={0.1}
            value={Math.min(position, duration || 0)}
            disabled={!duration}
            aria-label={`Seek ${name}`}
            aria-valuetext={`${clock(position)} of ${duration ? clock(duration) : "unknown duration"}`}
            onChange={(event) => seek(Number(event.target.value))}
            className="audio-seek mt-1 block h-6 w-full min-w-0 cursor-pointer disabled:cursor-default"
            style={{ "--audio-progress": `${progress}%` } as CSSProperties}
          />
          <span className="flex items-center gap-1 text-xs text-muted-foreground">
            <span className="mr-auto tabular-nums">
              <span>{clock(position)}</span>{" "}
              <span className="px-0.5 text-muted-foreground/70">/</span>{" "}
              <span>{duration ? clock(duration) : "—:—"}</span>
            </span>
            {waiting && (
              <span role="status" className="sr-only">
                Buffering audio
              </span>
            )}
            <Button
              size="sm"
              variant="ghost"
              className="h-7 min-w-8 px-1 text-xs tabular-nums"
              aria-label={`Playback speed ${speed}x`}
              title="Change playback speed"
              onClick={() => {
                const rates = [1, 1.25, 1.5, 2, 0.75];
                const next = rates[(rates.indexOf(speed) + 1) % rates.length];
                if (player.current && next) {
                  player.current.playbackRate = next;
                  setSpeed(next);
                }
              }}
            >
              {speed}×
            </Button>
            <Button
              size="icon-sm"
              variant="ghost"
              className="size-7"
              aria-label={`${muted ? "Unmute" : "Mute"} ${name}`}
              title={muted ? "Unmute" : "Mute"}
              onClick={() => {
                if (player.current) player.current.muted = !player.current.muted;
              }}
            >
              {muted ? <VolumeX className="size-3.5" /> : <Volume2 className="size-3.5" />}
            </Button>
          </span>
        </span>
      </span>
      {failedUrl === url && (
        <span role="alert" className="ml-[3.25rem] mt-2 block text-xs">
          <span className="block text-destructive">
            Could not play this audio. Check your connection and retry, or open the original file in
            a compatible app.
          </span>
          <Button
            size="sm"
            variant="outline"
            className="mt-2"
            onClick={() => {
              setFailedUrl("");
              player.current?.load();
            }}
          >
            Retry audio
          </Button>
        </span>
      )}
    </span>
  );
}

export function AudioPreview({
  name,
  mime,
  url,
  onInfo,
}: {
  name: string;
  mime: string;
  url: string;
  onInfo?: (info: MediaInfo) => void;
}) {
  return (
    <div className="absolute inset-0 flex min-h-0 min-w-0 items-center justify-center overflow-auto bg-muted/30 p-4">
      <section
        aria-label="Audio preview"
        className="my-auto w-full min-w-0 max-w-md rounded-xl border border-border bg-card p-4"
      >
        <AudioPlayer
          key={url}
          name={name}
          url={url}
          onInfo={onInfo}
          preload="metadata"
          metadata={audioFormat(mime)}
        />
      </section>
    </div>
  );
}
