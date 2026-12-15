import type { KeyboardEvent, PointerEvent } from "react";
import { useMessages, valueLabel } from "@/i18n";
import type { CanvasItem, Rect } from "@/lib/canvas";

const handles = [
  ["n", "top", "ns"],
  ["e", "right", "ew"],
  ["s", "bottom", "ns"],
  ["w", "left", "ew"],
  ["nw", "top left", "nwse"],
  ["ne", "top right", "nesw"],
  ["sw", "bottom left", "nesw"],
  ["se", "bottom right", "nwse"],
] as const;

export type FrameEdge = (typeof handles)[number][0];

export function FrameHandles({
  frame,
  zoom,
  onResize,
  onKeyDown,
}: {
  frame: CanvasItem;
  zoom: number;
  onResize: (event: PointerEvent, edge: FrameEdge) => void;
  onKeyDown: (event: KeyboardEvent, edge: FrameEdge) => void;
}) {
  const t = useMessages();

  return (
    <div
      className="pointer-events-none absolute z-20"
      style={{ left: frame.x, top: frame.y, width: frame.width, height: frame.height }}
    >
      {handles.map(([edge, label, cursor]) => {
        const horizontal = edge === "n" || edge === "s";
        const vertical = edge === "e" || edge === "w";
        const size = 14 / zoom;
        return (
          <button
            key={edge}
            type="button"
            data-resize={edge}
            aria-label={t("canvas.resize", {
              0: frame.title || valueLabel("frame"),
              1: valueLabel(label.replace(" ", "_")),
            })}
            title={t("common.resize", { 0: valueLabel(label.replace(" ", "_")) })}
            className="pointer-events-auto absolute flex touch-none items-center justify-center outline-none focus-visible:ring-2 focus-visible:ring-ring"
            style={{
              cursor: `${cursor}-resize`,
              left: horizontal ? size / 2 : (edge.includes("e") ? frame.width : 0) - size / 2,
              top: vertical ? size / 2 : (edge.includes("s") ? frame.height : 0) - size / 2,
              width: horizontal ? Math.max(0, frame.width - size) : size,
              height: vertical ? Math.max(0, frame.height - size) : size,
            }}
            onPointerDown={(event) => {
              event.stopPropagation();
              onResize(event, edge);
            }}
            onKeyDown={(event) => onKeyDown(event, edge)}
          >
            <span
              className="pointer-events-none shrink-0 rounded-[2px] border border-primary bg-card shadow-sm"
              style={{
                width: horizontal ? 16 : 8,
                height: vertical ? 16 : 8,
                transform: `scale(${1 / zoom})`,
              }}
            />
          </button>
        );
      })}
    </div>
  );
}

export function resizeFrame(item: CanvasItem, edge: FrameEdge, dx: number, dy: number): CanvasItem {
  function axis(
    start: number,
    length: number,
    delta: number,
    min: number,
    fromStart: boolean,
    fromEnd: boolean,
  ) {
    if (fromStart) {
      const shift = Math.max(
        -100_000 - start,
        length - 2400,
        Math.min(delta, length - min, 100_000 - start),
      );
      return [start + shift, length - shift];
    }
    return [start, fromEnd ? Math.max(min, Math.min(2400, length + delta)) : length];
  }
  const [x, width] = axis(item.x, item.width, dx, 160, edge.includes("w"), edge.includes("e"));
  const [y, height] = axis(item.y, item.height, dy, 120, edge.includes("n"), edge.includes("s"));
  return { ...item, x, y, width, height };
}

export function dropFrame(rect: Rect, frames: CanvasItem[]) {
  const x = rect.x + rect.width / 2;
  const y = rect.y + rect.height / 2;
  let target: CanvasItem | undefined;
  for (const frame of frames) {
    if (x < frame.x || y < frame.y || x > frame.x + frame.width || y > frame.y + frame.height)
      continue;
    if (!target || frame.width * frame.height <= target.width * target.height) target = frame;
  }
  return target;
}
