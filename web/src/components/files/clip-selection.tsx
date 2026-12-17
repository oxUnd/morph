import { useRef } from "react";
import { useMessages } from "@/i18n";
import { moveVideoRange, type VideoRange } from "@/lib/media-selection";

export function ClipSelection({
  start,
  end,
  duration,
  disabled,
  step,
  onMove,
  onCancel,
}: VideoRange & {
  duration: number;
  disabled: boolean;
  step: number;
  onMove: (start: number, end: number, commit: boolean) => void;
  onCancel: () => void;
}) {
  const t = useMessages();
  const drag = useRef<{ x: number; scale: number; origin: VideoRange; current: VideoRange } | null>(
    null,
  );
  return (
    <button
      type="button"
      aria-label={t("files.moveSelectedVideoRange")}
      className="absolute inset-0 w-full cursor-grab touch-none active:cursor-grabbing focus-visible:outline-2 focus-visible:-outline-offset-2 focus-visible:outline-ring"
      disabled={disabled}
      onPointerDown={(event) => {
        event.stopPropagation();
        const width = event.currentTarget.getBoundingClientRect().width;
        if (!width) return;
        event.currentTarget.setPointerCapture(event.pointerId);
        drag.current = {
          x: event.clientX,
          scale: (end - start) / width,
          origin: { start, end },
          current: { start, end },
        };
      }}
      onPointerMove={(event) => {
        const active = drag.current;
        if (!active) return;
        event.stopPropagation();
        active.current = moveVideoRange(
          active.origin,
          duration,
          "move",
          (event.clientX - active.x) * active.scale,
        );
        onMove(active.current.start, active.current.end, false);
      }}
      onPointerUp={(event) => {
        event.stopPropagation();
        const current = drag.current?.current;
        if (current) onMove(current.start, current.end, true);
        drag.current = null;
      }}
      onPointerCancel={() => {
        drag.current = null;
        onCancel();
      }}
      onKeyDown={(event) => {
        const amount = event.shiftKey ? 1 : step;
        const delta: Record<string, number> = {
          ArrowLeft: -amount,
          ArrowRight: amount,
          ArrowUp: amount,
          ArrowDown: -amount,
          Home: -duration,
          End: duration,
        };
        if (!Object.hasOwn(delta, event.key)) return;
        event.preventDefault();
        event.stopPropagation();
        const next = moveVideoRange({ start, end }, duration, "move", delta[event.key]);
        onMove(next.start, next.end, true);
      }}
    />
  );
}
