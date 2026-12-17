import type { Clip, Track } from "@elah/core";
import { useEditor, useMediaLibraryStore, usePlaybackStore } from "@elah/editor";
import { AudioLines, Volume2, VolumeX } from "lucide-react";
import { type RefObject, useLayoutEffect, useMemo, useState } from "react";
import { createPortal } from "react-dom";
import { Button } from "@/components/ui/button";
import { useMessages } from "@/i18n";

function Peaks({ part }: { part: Clip }) {
  const peaks = useMediaLibraryStore((s) =>
    part.assetId ? s.assets[part.assetId]?.waveform : undefined,
  );
  const path = useMemo(() => {
    if (!peaks) return "";
    return Array.from(peaks, (peak, i) => {
      const amplitude = Math.min(48, Math.max(1, Math.round(peak * 48)));
      return `M${i + 0.5} ${50 - amplitude}v${2 * amplitude}`;
    }).join("");
  }, [peaks]);
  if (!peaks?.length || !part.assetFrames) return null;
  const perFrame = peaks.length / part.assetFrames;
  const start = part.sourceStartFrame * perFrame;
  const width = part.durationFrames * (part.speed ?? 1) * perFrame;
  return (
    <svg
      aria-hidden="true"
      className="size-full"
      viewBox={`${start} 0 ${width} 100`}
      preserveAspectRatio="none"
    >
      <path d={path} stroke="currentColor" strokeWidth=".7" />
    </svg>
  );
}

// Elah only draws waveforms for standalone audio. Keep embedded sound
// attached to its video lane so edits never duplicate or desync audio.
export function CutSoundtrack({
  container,
  track,
  parts,
  select,
}: {
  container: RefObject<HTMLDivElement | null>;
  track: Track;
  parts: Clip[];
  select: (part: Clip) => void;
}) {
  const t = useMessages();
  const { engine } = useEditor();
  const zoom = usePlaybackStore((s) => s.zoom);
  const [lane, setLane] = useState<HTMLElement | null>(null);
  useLayoutEffect(() => {
    setLane(
      container.current?.querySelector<HTMLElement>(
        `[data-elah-lane][data-track-id="${CSS.escape(track.id)}"]`,
      ) ?? null,
    );
  }, [container, track.id]);
  const label = lane?.previousElementSibling;
  if (!lane || !label) return null;
  const mute = t(track.muted ? "cut.unmute" : "cut.mute");
  return (
    <>
      {createPortal(
        <div className="cut-original absolute inset-x-0 top-full flex h-16 items-center gap-2 border-b bg-card px-2.5 text-xs font-medium text-muted-foreground">
          <AudioLines className="size-3.5" />
          {t("cut.originalAudio")}
          <Button
            size="icon-compact"
            variant="ghost"
            disabled={track.locked}
            className="ml-auto"
            aria-label={mute}
            title={mute}
            onClick={(e) => {
              e.stopPropagation();
              engine.updateTrack(track.id, { muted: !track.muted });
            }}
          >
            {track.muted ? <VolumeX /> : <Volume2 />}
          </Button>
        </div>,
        label,
      )}
      {createPortal(
        <div className="absolute inset-x-0 top-full h-16 border-b py-1.5">
          {parts.map((part) => (
            <button
              type="button"
              className="absolute h-[52px] overflow-hidden rounded bg-[var(--cut-audio-bg)] text-primary hover:ring-1 hover:ring-primary"
              key={part.id}
              disabled={track.locked || part.locked}
              aria-label={`${t("cut.originalAudio")} · ${part.name}`}
              style={{
                left: part.startFrame * zoom,
                width: part.durationFrames * zoom,
                opacity:
                  track.muted || track.disabled || part.disabled || part.volume === 0 ? 0.4 : 1,
              }}
              onPointerDown={(e) => e.stopPropagation()}
              onClick={() => select(part)}
            >
              <Peaks part={part} />
            </button>
          ))}
        </div>,
        lane,
      )}
    </>
  );
}
