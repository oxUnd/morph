import { type ReactNode, useLayoutEffect, useRef, useState } from "react";
import { useMessages } from "@/i18n";
import type { Rect, Viewport } from "@/lib/canvas";

type Size = Pick<Rect, "width" | "height">;

export function selectionToolbarPosition(box: Rect, view: Viewport, pane: Size, bar: Size) {
  const inset = 8;
  const gap = 12;
  const start = view.x + box.x * view.zoom;
  const end = start + box.width * view.zoom;
  const center = (start + end) / 2;
  const top = view.y + box.y * view.zoom;
  const bottom = top + box.height * view.zoom;
  const left = Math.max(inset, Math.min(center - bar.width / 2, pane.width - bar.width - inset));
  const above = top - gap - bar.height;
  const below = bottom + gap;
  if (
    pane.width &&
    pane.height &&
    (bottom <= 0 || top >= pane.height || end <= 0 || start >= pane.width)
  )
    return null;
  if (above >= inset) return { left, top: above };
  // Leave the bottom corners available for the tool picker and zoom controls.
  const footer = left < 84 || left + bar.width > pane.width - 168 ? 56 : inset;
  if (below + bar.height <= pane.height - footer) return { left, top: below };
  // Keep the top and bottom resize handles free on tall frames.
  const sideTop = Math.max(inset, Math.min(top, pane.height - bar.height - inset));
  if (end + gap + bar.width <= pane.width - inset) return { left: end + gap, top: sideTop };
  if (start - gap - bar.width >= inset) return { left: start - gap - bar.width, top: sideTop };

  // With no exterior space, stay inside the pane and clear the nearest edge.
  const lowest = Math.max(inset, pane.height - footer - bar.height);
  const inside = top < 0 ? inset : Math.min(lowest, bottom - gap - bar.height);
  return { left, top: Math.max(inset, inside) };
}

export function CanvasSelectionToolbar({
  box,
  view,
  pane,
  hidden,
  children,
}: {
  box: Rect;
  view: Viewport;
  pane: Size;
  hidden: boolean;
  children: ReactNode;
}) {
  const t = useMessages();

  const ref = useRef<HTMLDivElement>(null);
  const [size, setSize] = useState({ width: 0, height: 0 });
  useLayoutEffect(() => {
    const bar = ref.current;
    if (!bar) return;
    const measure = () => setSize({ width: bar.offsetWidth, height: bar.offsetHeight });
    measure();
    if (typeof ResizeObserver === "undefined") return;
    const observer = new ResizeObserver(measure);
    observer.observe(bar);
    return () => observer.disconnect();
  }, []);
  const position = selectionToolbarPosition(box, view, pane, size);
  return (
    <div
      ref={ref}
      role="toolbar"
      aria-label={t("canvas.selectedCanvasItems")}
      style={{
        ...position,
        visibility: hidden || !position ? "hidden" : undefined,
      }}
      className="absolute z-20 flex w-max max-w-[calc(100%-1rem)] items-center gap-0.5 overflow-x-auto rounded-xl border border-border bg-card px-1 py-0.5 shadow-md [&>*]:shrink-0"
    >
      {children}
    </div>
  );
}
