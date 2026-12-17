import * as Slider from "@radix-ui/react-slider";
import { Pause, Play, StepBack, StepForward, Volume2, VolumeX } from "lucide-react";
import { type RefObject, useEffect, useEffectEvent, useMemo, useRef, useState } from "react";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { useMessages } from "@/i18n";
import type { MediaInfo } from "@/lib/files";
import { mediaClock, mediaFrameRate } from "@/lib/media-info";
import { cn } from "@/lib/utils";
import { canvasClipLimits, clipTimes, uploadClipLimits, videoScale } from "@/lib/video-timing";
import { ClipSelection } from "./clip-selection";
import { VideoFilmstrip } from "./video-filmstrip";

interface Timing {
  start_time: number;
  duration?: number;
}

function clock(time: number) {
  const ms = Math.round(time * 1000);
  return `${mediaClock(ms / 1000)}.${String(ms % 1000).padStart(3, "0")}`;
}

function Seconds({
  label,
  value,
  max,
  change,
}: {
  label: string;
  value: number;
  max: number;
  change: (value: number) => void;
}) {
  const [draft, setDraft] = useState<string>();
  return (
    <label className="flex items-center gap-1.5 text-muted-foreground">
      {label}
      <Input
        type="number"
        density="compact"
        className="w-24 text-foreground tabular-nums"
        min={0}
        max={max}
        step="any"
        value={draft ?? Number(value.toFixed(6))}
        onChange={(event) => setDraft(event.currentTarget.value)}
        onBlur={(event) => {
          const next = event.currentTarget.valueAsNumber;
          setDraft(undefined);
          if (draft !== undefined && Number.isFinite(next))
            change(Math.min(max, Math.max(0, next)));
        }}
        onKeyDown={(event) => {
          if (event.key === "Enter") {
            event.preventDefault();
            event.currentTarget.blur();
          }
        }}
      />
    </label>
  );
}

export interface VideoTimingProps {
  src: string;
  name: string;
  info?: MediaInfo;
  layout: "inspector" | "sheet" | "upload";
  unavailable?: boolean;
  videoRef?: RefObject<HTMLVideoElement | null>;
  onReady?: (duration: number) => void;
  start: number;
  length?: number;
  disabled: boolean;
  onChange: (selection: Timing) => void;
  onBlocked?: (blocked: boolean) => void;
}

export default function VideoTiming({
  src,
  name,
  info,
  layout,
  unavailable,
  videoRef,
  onReady,
  start,
  length,
  disabled,
  onChange,
  onBlocked,
}: VideoTimingProps) {
  const t = useMessages();
  const upload = layout === "upload";
  const limits = upload ? uploadClipLimits : canvasClipLimits;
  const ownVideo = useRef<HTMLVideoElement>(null);
  const video = videoRef ?? ownVideo;
  const [loaded, setLoaded] = useState(0);
  const [loadError, setFailed] = useState(false);
  const failed = loadError || !!unavailable;
  const [measuredRate, setMeasuredRate] = useState<number>();
  const [seeking, setSeeking] = useState(false);
  const [muted, setMuted] = useState(true);
  const [playing, setPlaying] = useState(false);
  const presented = useRef<number | undefined>(undefined);
  const [pausedAt, setPausedAt] = useState<number>();
  const [position, setPosition] = useState(start);
  const [drag, setDrag] = useState<Timing>();
  const [atEnd, setAtEnd] = useState(false);
  const trim = length !== undefined;
  const duration = Math.min(loaded || info?.duration_seconds || 0, limits.end);
  const fps = info?.frame_rate ?? measuredRate;
  const { rate, units, count, last, tick, time } = useMemo(
    () => videoScale(duration, fps),
    [duration, fps],
  );
  const short = trim && duration > 0 && duration < limits.min;
  const outside = duration > 0 && (trim ? start + limits.min > duration + 1e-9 : start >= duration);
  const blocked =
    (!failed && (!loaded || playing)) ||
    short ||
    outside ||
    !!drag ||
    (upload && (failed || (!trim && seeking)));
  const from = drag?.start_time ?? start;
  const to = Math.min(duration || limits.end, from + (drag?.duration ?? length ?? 0));
  const first = Math.min(last, tick(from));
  const end = Math.min(count, tick(to));
  const frame = playing ? Math.min(last, tick(position)) : first;
  const values = trim ? [first, end] : [frame];
  const cursor = pausedAt ?? (trim && atEnd ? to : from);
  const playLabel = playing
    ? t("common.pause")
    : trim
      ? t("files.previewSelectedClip")
      : t("common.play");
  const muteLabel = muted ? t("common.unmute") : t("common.mute");

  useEffect(() => {
    onBlocked?.(blocked);
  }, [blocked, onBlocked]);
  useEffect(() => () => onBlocked?.(false), [onBlocked]);

  useEffect(() => {
    if (failed || loaded) return;
    const id = window.setTimeout(() => setFailed(true), 15000);
    return () => window.clearTimeout(id);
  }, [failed, loaded]);

  useEffect(() => {
    if (trim) return;
    setPausedAt(undefined);
    setAtEnd(false);
    setDrag(undefined);
  }, [trim]);

  function metadata(player: HTMLVideoElement, ready: boolean) {
    const seconds = player.duration;
    if (!Number.isFinite(seconds) || seconds <= 0) return;
    setLoaded(seconds);
    if (ready) onReady?.(Math.min(seconds, limits.end));
  }

  // Local blobs can finish loading while the lazy editor is still suspended.
  const syncMedia = useEffectEvent((player: HTMLVideoElement) =>
    metadata(player, player.readyState >= 2),
  );
  useEffect(() => {
    const player = video.current;
    if (src && player?.readyState) syncMedia(player);
  }, [src, video]);

  // Coalesce rapid pointer events into a single seek per paint. Seek inside
  // the frame so fractional frame boundaries display consistently in browsers.
  useEffect(() => {
    const player = video.current;
    if (!player || !loaded || playing || pausedAt !== undefined) return;
    const offset = rate ? 0.25 / rate : 0;
    const target = trim
      ? atEnd
        ? cursor - Math.max(offset, 0.001)
        : cursor
      : time(first) + offset;
    const next = Math.max(0, Math.min(loaded - 0.000001, first === 0 && !trim ? 0 : target));
    if (Math.abs(player.currentTime - next) < 0.000001 && !player.seeking) {
      if (upload) setSeeking(false);
      return;
    }
    if (upload) setSeeking(true);
    const id = requestAnimationFrame(() => {
      player.currentTime = next;
    });
    return () => cancelAnimationFrame(id);
  }, [loaded, playing, cursor, atEnd, first, rate, trim, time, pausedAt, video, upload]);

  useEffect(() => {
    const player = video.current;
    if (!player || !playing) return;
    // During extraction use the presented frame timestamp when available.
    // An animation clock also handles browsers without frame callbacks and
    // stops range playback at the out point even for low-frame-rate clips.
    if (!trim && player.requestVideoFrameCallback) {
      const next: VideoFrameRequestCallback = (_, { mediaTime }) => {
        presented.current = mediaTime;
        setPosition(mediaTime);
        id = player.requestVideoFrameCallback(next);
      };
      let id = player.requestVideoFrameCallback(next);
      return () => player.cancelVideoFrameCallback(id);
    }
    let id: number;
    const advance = () => {
      if (player.paused) return;
      if (trim && player.currentTime >= to) {
        player.pause();
        return;
      }
      setPosition(player.currentTime);
      id = requestAnimationFrame(advance);
    };
    advance();
    return () => cancelAnimationFrame(id);
  }, [playing, to, trim, video]);

  function toggle() {
    const player = video.current;
    if (!player) return;
    if (!player.paused) {
      player.pause();
      return;
    }
    if (trim) player.currentTime = pausedAt ?? from;
    else if (first === last) player.currentTime = 0;
    presented.current = undefined;
    setAtEnd(false);
    setPosition(player.currentTime);
    void player.play().catch(() => setPlaying(false));
  }

  function select(next: number[], commit: boolean) {
    const movingEnd = trim && next[0] === first && (next[1] !== end || atEnd);
    // Only quantize the handle being moved. A saved timestamp need not be
    // on a frame boundary, especially for rates like 30000/1001.
    const selection = trim
      ? movingEnd
        ? clipTimes(start, time(next[1]), duration, true, limits)
        : clipTimes(time(next[0]), start + length, duration, false, limits)
      : { start_time: time(Math.min(last, next[0])) };
    setPausedAt(undefined);
    setAtEnd(movingEnd);
    setDrag(commit ? undefined : selection);
    if (commit) onChange(selection);
  }

  function move(startTime: number, endTime: number, commit: boolean) {
    const selection = { start_time: startTime, duration: Number((endTime - startTime).toFixed(6)) };
    setAtEnd(false);
    setPausedAt(undefined);
    setDrag(commit ? undefined : selection);
    if (commit) onChange(selection);
  }

  return (
    <fieldset disabled={disabled} className="flex min-w-0 flex-1 flex-col gap-2 tabular-nums">
      {!failed && (
        <>
          <div
            className={cn(
              "relative overflow-hidden rounded-lg bg-black",
              layout === "inspector"
                ? "aspect-video"
                : upload
                  ? "h-[clamp(9rem,38dvh,24rem)]"
                  : "min-h-32 flex-1",
            )}
          >
            <video
              ref={video}
              src={src || undefined}
              className="absolute inset-0 size-full object-contain"
              playsInline
              muted={muted}
              preload={upload ? "auto" : "metadata"}
              aria-label={t("common.preview", { 0: name })}
              onLoadedMetadata={(event) => metadata(event.currentTarget, false)}
              onLoadedData={(event) => metadata(event.currentTarget, true)}
              onSeeking={() => {
                if (upload) setSeeking(true);
              }}
              onSeeked={() => {
                if (upload) setSeeking(false);
              }}
              onError={() => {
                onReady?.(0);
                setPlaying(false);
                setFailed(true);
              }}
              onPlay={() => setPlaying(true)}
              onPause={(event) => {
                setPlaying(false);
                const current = event.currentTarget.currentTime;
                if (trim) {
                  setAtEnd(current >= to);
                  setPausedAt(current >= to ? undefined : current);
                } else if (!disabled) {
                  const index =
                    presented.current === undefined
                      ? Math.floor(current * units)
                      : tick(presented.current);
                  onChange({ start_time: time(Math.min(last, index)) });
                }
              }}
            />
            <button
              type="button"
              tabIndex={-1}
              aria-label={t("common.preview", { 0: name })}
              disabled={!loaded || short || outside}
              className="absolute inset-0"
              onClick={toggle}
            />
            {!loaded && (
              <p className="absolute inset-0 grid place-items-center text-white">
                {t("common.loading")}
              </p>
            )}
          </div>
          <div className="flex flex-wrap items-center gap-1">
            {!trim && rate && (
              <Button
                type="button"
                variant="ghost"
                size="icon-compact"
                disabled={playing || !loaded || first === 0}
                aria-label={t("canvas.previousFrame")}
                title={t("canvas.previousFrame")}
                onClick={() => select([first - 1], true)}
              >
                <StepBack />
              </Button>
            )}
            <Button
              type="button"
              variant="secondary"
              size={trim ? "compact" : "icon-compact"}
              disabled={!loaded || short || outside}
              onClick={toggle}
              aria-label={playLabel}
              title={playLabel}
            >
              {playing ? <Pause /> : <Play />}
              {trim && playLabel}
            </Button>
            {!trim && rate && (
              <Button
                type="button"
                variant="ghost"
                size="icon-compact"
                disabled={playing || !loaded || first >= last}
                aria-label={t("canvas.nextFrame")}
                title={t("canvas.nextFrame")}
                onClick={() => select([first + 1], true)}
              >
                <StepForward />
              </Button>
            )}
            <span className="ml-1 font-mono text-xs">
              {clock(playing ? position : cursor)}
              <span className="text-muted-foreground"> / {mediaClock(duration)}</span>
            </span>
            {info?.has_audio !== false && (
              <Button
                type="button"
                variant="ghost"
                size="icon-compact"
                className="ml-auto"
                aria-label={muteLabel}
                title={muteLabel}
                onClick={() => setMuted(!muted)}
              >
                {muted ? <VolumeX /> : <Volume2 />}
              </Button>
            )}
          </div>
          <Slider.Root
            role="group"
            aria-label={trim ? t("files.videoClipTimeline") : t("chat.videoFramePosition")}
            className="relative mx-2 my-1 flex h-10 touch-none select-none items-center cursor-pointer"
            disabled={!loaded || disabled || playing || short || (!trim && !last)}
            max={trim ? count : Math.max(1, last)}
            value={values}
            thumbAlignment="center"
            minStepsBetweenThumbs={trim ? Math.ceil(limits.min * units) : 0}
            preserveThumbOrder
            onValueChange={(next) => select(next, false)}
            onValueCommit={(next) => select(next, true)}
            onPointerUp={() => setDrag(undefined)}
            onPointerCancel={() => setDrag(undefined)}
          >
            <Slider.Track className="relative h-full w-full overflow-hidden rounded-md bg-muted">
              {loaded > 0 && (
                <VideoFilmstrip
                  src={src}
                  duration={duration}
                  onRate={upload ? setMeasuredRate : undefined}
                />
              )}
              {trim && (
                <>
                  <Slider.Range className="absolute inset-y-0 border-y-2 border-primary shadow-[0_0_0_100vw_rgb(0_0_0/0.6)]">
                    <ClipSelection
                      start={from}
                      end={to}
                      duration={duration}
                      disabled={disabled || playing || short || !loaded}
                      step={rate ? 1 / rate : 0.05}
                      onMove={move}
                      onCancel={() => setDrag(undefined)}
                    />
                  </Slider.Range>
                  {(playing || pausedAt !== undefined) && (
                    <span
                      className="absolute inset-y-0 w-0.5 bg-white"
                      style={{ left: `${((playing ? position : cursor) / duration) * 100}%` }}
                    />
                  )}
                </>
              )}
            </Slider.Track>
            {values.map((value, index) => (
              <Slider.Thumb
                key={index === 1 ? "end" : "start"}
                aria-label={
                  trim
                    ? index
                      ? t("canvas.clipEnd")
                      : t("canvas.clipStart")
                    : t("chat.videoFramePosition")
                }
                onKeyDown={(event) => {
                  if (!trim || disabled || playing || short || !loaded || (!event.shiftKey && rate))
                    return;
                  const direction = ["ArrowLeft", "ArrowDown"].includes(event.key)
                    ? -1
                    : ["ArrowRight", "ArrowUp"].includes(event.key)
                      ? 1
                      : 0;
                  if (!direction) return;
                  event.preventDefault();
                  const delta = direction * (event.shiftKey ? 1 : 0.05);
                  setAtEnd(!!index);
                  setPausedAt(undefined);
                  onChange(
                    clipTimes(
                      index ? from : from + delta,
                      index ? to + delta : to,
                      duration,
                      !!index,
                      limits,
                    ),
                  );
                }}
                aria-valuetext={t("common.seconds", { 0: time(value).toFixed(3) })}
                className={cn(
                  "grid h-12 w-4 place-items-center rounded focus-visible:outline-2 focus-visible:outline-ring",
                  trim
                    ? "bg-primary shadow"
                    : "after:h-12 after:w-1 after:rounded-full after:bg-primary after:ring-1 after:ring-black/60",
                )}
              >
                {trim && (
                  <span className="pointer-events-none h-4 w-0.5 rounded bg-primary-foreground" />
                )}
              </Slider.Thumb>
            ))}
          </Slider.Root>
        </>
      )}
      {failed && (
        <p className="text-muted-foreground">
          {upload
            ? t("chat.thisVideoCannotBePreviewedByYourBrowser")
            : t("canvas.previewTimingUnavailable")}
        </p>
      )}
      {failed && upload ? null : short ? (
        <p className="text-warning">{upload ? t("chat.clipTooShort") : t("canvas.clipTooShort")}</p>
      ) : (
        <fieldset disabled={playing} className="flex flex-wrap items-center gap-2">
          <Seconds
            label={trim ? t("common.startS") : t("canvas.frameSeconds")}
            value={playing && !trim ? Number(position.toFixed(3)) : from}
            max={duration ? (trim ? Math.min(86400, duration - limits.min) : time(last)) : 86400}
            change={(value) => {
              setPausedAt(undefined);
              setAtEnd(false);
              if (trim) {
                const end =
                  to >= value + limits.min && to <= value + limits.max ? to : value + length;
                onChange(clipTimes(value, end, duration || limits.end, true, limits));
              } else onChange({ start_time: duration ? time(Math.min(last, tick(value))) : value });
            }}
          />
          {trim && (
            <Seconds
              label={t("canvas.endSeconds")}
              value={to}
              max={duration || limits.end}
              change={(value) => {
                setPausedAt(undefined);
                setAtEnd(true);
                onChange(clipTimes(from, value, duration || limits.end, true, limits));
              }}
            />
          )}
          <span className="ml-auto text-muted-foreground">
            {trim
              ? t("canvas.selectedSeconds", { 0: Math.max(0, to - from).toFixed(3) })
              : rate && loaded
                ? t("canvas.frameAtRate", { 0: frame + 1, 1: mediaFrameRate(rate) })
                : "PNG"}
          </span>
        </fieldset>
      )}
      {outside && !short && <p className="text-warning">{t("canvas.startOutsideVideo")}</p>}
    </fieldset>
  );
}
