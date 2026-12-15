import { Pause, Play, RotateCcw, ZoomIn, ZoomOut } from "lucide-react";
import { useRef, useState } from "react";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { useManagedFile } from "@/hooks/use-managed-file";
import { useMessages } from "@/i18n";
import type { CanvasFileItem } from "@/lib/canvas-creative";
import { useFileManager } from "@/lib/file-context";

import { CanvasSelect } from "./canvas-select";

export function CanvasComparison({
  sessionId,
  left,
  right,
}: {
  sessionId: string;
  left: CanvasFileItem;
  right: CanvasFileItem;
}) {
  const t = useMessages();

  const manager = useFileManager();
  const first = useManagedFile(sessionId, left.file, {
    canvasFile: manager?.canvasOnly ? { itemId: left.id, file: left.file } : undefined,
  });
  const second = useManagedFile(sessionId, right.file, {
    canvasFile: manager?.canvasOnly ? { itemId: right.id, file: right.file } : undefined,
  });
  const urls = [first.streamUrl || first.objectUrl, second.streamUrl || second.objectUrl];
  const images = left.file.mime.startsWith("image/") && right.file.mime.startsWith("image/");
  const media =
    /^(video|audio)\//.test(left.file.mime) &&
    left.file.mime.split("/")[0] === right.file.mime.split("/")[0];
  const [view, setView] = useState({ zoom: 1, x: 0, y: 0 });
  const [mode, setMode] = useState<"side" | "slider">("side");
  const [split, setSplit] = useState(50);
  const [playing, setPlaying] = useState(false);
  const [time, setTime] = useState(0);
  const [duration, setDuration] = useState(0);
  const [error, setError] = useState("");
  const players = useRef<(HTMLMediaElement | null)[]>([]);
  const drag = useRef<{ x: number; y: number; startX: number; startY: number } | null>(null);
  if (!images && !media) return null;
  const zoom = (factor: number) =>
    setView((view) => ({ ...view, zoom: Math.max(1, Math.min(8, view.zoom * factor)) }));
  async function play() {
    try {
      if (playing)
        players.current.forEach((player) => {
          player?.pause();
        });
      else await Promise.all(players.current.map((player) => player?.play()));
      setPlaying(!playing);
      setError("");
    } catch {
      players.current.forEach((player) => {
        player?.pause();
      });
      setPlaying(false);
      setError(t("canvas.playbackFailedCheckBrowserFormatSupportAndFile"));
    }
  }
  const preview = (index: number) =>
    images ? (
      <img
        src={urls[index]}
        alt={t("canvas.comparison", {
          0: index ? t("common.right") : t("common.left"),
          1: index ? right.file.name : left.file.name,
        })}
        draggable={false}
        className="h-full w-full object-contain"
        style={{ transform: `translate(${view.x}px, ${view.y}px) scale(${view.zoom})` }}
        onError={() => setError(t("canvas.couldNotDisplayComparisonMedia"))}
      />
    ) : (
      (() => {
        const Component = left.file.mime.startsWith("video/") ? "video" : "audio";
        return (
          <Component
            ref={(element) => {
              players.current[index] = element;
            }}
            src={urls[index]}
            aria-label={t("canvas.synchronizedPlayback", {
              0: index ? t("common.right") : t("common.left"),
            })}
            className="h-full w-full object-contain"
            preload="metadata"
            onLoadedMetadata={() => {
              const lengths = players.current.map((player) => player?.duration ?? 0);
              setDuration(
                lengths.every((length) => Number.isFinite(length) && length > 0)
                  ? Math.min(...lengths)
                  : 0,
              );
            }}
            onTimeUpdate={
              index
                ? undefined
                : () => {
                    const first = players.current[0],
                      other = players.current[1];
                    if (!first) return;
                    setTime(first.currentTime);
                    if (other && Math.abs(other.currentTime - first.currentTime) > 0.2)
                      other.currentTime = first.currentTime;
                  }
            }
            onEnded={() => {
              players.current.forEach((player) => {
                player?.pause();
              });
              setPlaying(false);
            }}
            onError={() => setError(t("canvas.thisBrowserCannotPlayOneOfTheseResults"))}
          />
        );
      })()
    );
  return (
    <section
      aria-label={t("canvas.synchronizedComparison")}
      className="shrink-0 border-b border-border"
    >
      <div className="flex flex-wrap items-center gap-1 px-2 py-1">
        {images ? (
          <>
            <Button
              size="icon-xs"
              variant="ghost"
              aria-label={t("canvas.zoomOutComparison")}
              onClick={() => zoom(1 / 1.25)}
            >
              <ZoomOut />
            </Button>
            <span className="text-caption">{Math.round(view.zoom * 100)}%</span>
            <Button
              size="icon-xs"
              variant="ghost"
              aria-label={t("canvas.zoomInComparison")}
              onClick={() => zoom(1.25)}
            >
              <ZoomIn />
            </Button>
            <Button
              size="icon-xs"
              variant="ghost"
              aria-label={t("canvas.resetComparisonView")}
              onClick={() => setView({ zoom: 1, x: 0, y: 0 })}
            >
              <RotateCcw />
            </Button>

            <CanvasSelect
              aria-label={t("canvas.imageComparisonMode")}
              value={mode}
              className="ml-auto w-40"
              onValueChange={(value) => setMode(value as typeof mode)}
              options={[
                { value: "side", label: t("common.sideBySide") },
                { value: "slider", label: t("canvas.beforeAfterSlider") },
              ]}
            />
          </>
        ) : (
          <>
            <Button
              size="icon-xs"
              variant="ghost"
              aria-label={playing ? t("canvas.pauseBothVersions") : t("canvas.playBothVersions")}
              disabled={urls.some((url) => !url)}
              onClick={() => void play()}
            >
              {playing ? <Pause /> : <Play />}
            </Button>
            <Input
              density="compact"
              type="range"
              aria-label={t("canvas.synchronizedPlaybackPosition")}
              min={0}
              max={duration || 1}
              step={0.01}
              value={Math.min(time, duration || 1)}
              disabled={!duration}
              onChange={(event) => {
                const time = Number(event.target.value);
                players.current.forEach((player) => {
                  if (player) player.currentTime = time;
                });
                setTime(time);
              }}
              className="min-w-0 flex-1"
            />
            <span className="text-caption">
              {time.toFixed(1)} / {duration.toFixed(1)} {t("common.s")}
            </span>
          </>
        )}
      </div>
      <div
        className={`relative h-[clamp(8rem,30dvh,12rem)] touch-none overflow-hidden bg-muted/30 ${mode === "side" || !images ? "grid grid-cols-2 gap-px" : ""}`}
        onPointerDown={(event) => {
          if (!images || view.zoom === 1) return;
          event.currentTarget.setPointerCapture(event.pointerId);
          drag.current = { x: event.clientX, y: event.clientY, startX: view.x, startY: view.y };
        }}
        onPointerMove={(event) => {
          const current = drag.current;
          if (current)
            setView((view) => ({
              ...view,
              x: Math.max(-2000, Math.min(2000, current.startX + event.clientX - current.x)),
              y: Math.max(-2000, Math.min(2000, current.startY + event.clientY - current.y)),
            }));
        }}
        onPointerUp={() => {
          drag.current = null;
        }}
        onPointerCancel={() => {
          drag.current = null;
        }}
      >
        {[0, 1].map((index) => (
          <div
            key={index}
            className={`${mode === "slider" && images ? "absolute inset-0" : "relative"} min-w-0 overflow-hidden`}
            style={
              mode === "slider" && images && index === 1
                ? { clipPath: `inset(0 0 0 ${split}%)` }
                : undefined
            }
          >
            {urls[index] ? (
              preview(index)
            ) : (
              <p role="status" className="p-4 text-xs">
                {t("canvas.loadingComparison")}
              </p>
            )}
          </div>
        ))}
        {mode === "slider" && images && (
          <div
            className="pointer-events-none absolute inset-y-0 w-px bg-primary"
            style={{ left: `${split}%` }}
          />
        )}
      </div>
      {images && mode === "slider" && (
        <Input
          density="compact"
          type="range"
          aria-label={t("canvas.beforeAfterSplit")}
          min={0}
          max={100}
          value={split}
          onChange={(event) => setSplit(Number(event.target.value))}
          className="block w-full"
        />
      )}
      {error ||
      first.metadata.error ||
      first.content.error ||
      second.metadata.error ||
      second.content.error ? (
        <p role="alert" className="p-2 text-xs text-destructive">
          {error || t("canvas.comparisonFilesCouldNotBeLoadedRestoreFile")}
        </p>
      ) : null}
    </section>
  );
}
