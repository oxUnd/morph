import { CornerDownRight, GripHorizontal, Lock, type LucideIcon } from "lucide-react";
import {
  type KeyboardEvent,
  type PointerEvent,
  type ReactNode,
  useLayoutEffect,
  useRef,
} from "react";
import { CANVAS_CARD_HEADER_HEIGHT, CANVAS_CARD_TITLE_SIZE, type Rect } from "@/lib/canvas";
import { cn } from "@/lib/utils";

export function CanvasCard({
  id,
  label,
  title,
  selectionLabel,
  icon: Icon,
  rect,
  selected,
  locked,
  frame,
  generation,
  movable,
  resizable,
  onPointerDown,
  onKeyDown,
  onDoubleClick,
  onResize,
  children,
  autoHeight = false,
  onMeasure,
}: {
  id: string;
  label: string;
  title: string;
  selectionLabel?: string;
  icon: LucideIcon;
  rect: Rect;
  selected: boolean;
  locked?: boolean;
  frame?: boolean;
  generation?: boolean;
  movable: boolean;
  resizable: boolean;
  onPointerDown: (event: PointerEvent) => void;
  onKeyDown: (event: KeyboardEvent) => void;
  onDoubleClick?: () => void;
  onResize: (event: PointerEvent) => void;
  children: ReactNode;
  autoHeight?: boolean;
  onMeasure?: (size: { width: number; height: number }) => void;
}) {
  const element = useRef<HTMLElement>(null);
  const measured = useRef(onMeasure);
  measured.current = onMeasure;
  useLayoutEffect(() => {
    const card = element.current;
    if (!autoHeight || !card) return;
    const measure = () => {
      if (card.offsetWidth > 0 && card.offsetHeight > 0)
        measured.current?.({ width: card.offsetWidth, height: card.offsetHeight });
    };
    measure();
    const observer = typeof ResizeObserver === "undefined" ? null : new ResizeObserver(measure);
    observer?.observe(card);
    return () => observer?.disconnect();
  }, [autoHeight]);
  return (
    <section
      ref={element}
      aria-label={label}
      data-canvas-item={id}
      className={cn(
        "group/canvas-item absolute flex flex-col rounded border bg-card text-card-foreground shadow-sm",
        generation && "rounded-xl",
        selected ? "border-primary ring-2 ring-primary/25" : "border-border",
        frame ? "z-0 border-dashed bg-primary/5 shadow-none" : "z-10",
      )}
      style={{
        left: rect.x,
        top: rect.y,
        width: rect.width,
        height: autoHeight ? "auto" : rect.height,
      }}
    >
      <button
        type="button"
        aria-label={selectionLabel ?? `Select ${title}`}
        aria-pressed={selected}
        title={title}
        style={{
          height: generation ? 36 : CANVAS_CARD_HEADER_HEIGHT,
          fontSize: generation ? 12 : CANVAS_CARD_TITLE_SIZE,
        }}
        className={cn(
          "flex shrink-0 touch-none items-center gap-1 rounded-t px-1.5 text-left font-normal leading-normal text-muted-foreground outline-none focus-visible:ring-2 focus-visible:ring-ring",
          generation && "gap-2 rounded-t-xl px-3 font-medium text-foreground",
          movable && "cursor-grab active:cursor-grabbing",
        )}
        onPointerDown={onPointerDown}
        onKeyDown={onKeyDown}
        onDoubleClick={onDoubleClick}
      >
        <Icon className={generation ? "size-4 shrink-0 text-primary" : "size-3 shrink-0"} />
        <span className="min-w-0 flex-1 truncate">{title}</span>
        {locked ? (
          <Lock className="size-3" />
        ) : (
          <GripHorizontal
            className={cn(
              "size-3 shrink-0 transition-opacity group-hover/canvas-item:opacity-50 group-focus-within/canvas-item:opacity-50",
              selected ? "opacity-50" : "opacity-0",
            )}
          />
        )}
      </button>
      {children}
      {resizable && (
        <button
          type="button"
          aria-label="Resize canvas item"
          title="Drag to resize; use arrow keys for precise sizing"
          className="absolute -bottom-2 -right-2 flex size-5 touch-none items-center justify-center rounded border border-primary bg-card text-primary shadow-sm outline-none focus-visible:ring-2 focus-visible:ring-ring"
          onPointerDown={onResize}
          onKeyDown={onKeyDown}
          data-resize
        >
          <CornerDownRight className="size-3" />
        </button>
      )}
    </section>
  );
}
