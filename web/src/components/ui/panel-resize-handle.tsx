import { useEffect, useLayoutEffect, useRef, useState } from "react";
import { createPortal } from "react-dom";
import { useMessages } from "@/i18n";
import { cn } from "@/lib/utils";

export function PanelResizeHandle({
  label,
  controls,
  edge,
  width,
  min,
  max,
  collapseAt,
  onChange,
  onCommit,
  onCancel,
  onReset,
  className,
}: {
  label: string;
  controls: string;
  edge: "left" | "right";
  width: number;
  min: number;
  max: number;
  /** Dragging this far in reports a collapsed width of zero. */
  collapseAt?: number;
  onChange: (width: number) => void;
  onCommit: (width: number) => void;
  onCancel: () => void;
  onReset: () => void;
  className?: string;
}) {
  const t = useMessages();

  const drag = useRef<{ pointer: number; x: number; start: number } | null>(null);
  const element = useRef<HTMLDivElement>(null);
  const [dragging, setDragging] = useState(false);
  const direction = edge === "right" ? 1 : -1;
  const clamp = (value: number) => Math.round(Math.max(min, Math.min(max, value)));
  const widthAt = (start: number, origin: number, x: number) => {
    const value = start + (x - origin) * direction;
    return collapseAt !== undefined && value <= collapseAt ? 0 : clamp(value);
  };
  const finish = (releaseX?: number) => {
    const current = drag.current;
    if (!current) return;
    drag.current = null;
    setDragging(false);
    if (releaseX !== undefined) onCommit(widthAt(current.start, current.x, releaseX));
    else onCancel();
    if (element.current?.hasPointerCapture(current.pointer))
      element.current.releasePointerCapture(current.pointer);
  };
  const complete = useRef(finish);
  complete.current = finish;
  useLayoutEffect(() => {
    if (!dragging) return;
    const { userSelect, cursor } = document.body.style;
    document.body.style.userSelect = "none";
    document.body.style.cursor = "col-resize";
    return () => {
      document.body.style.userSelect = userSelect;
      document.body.style.cursor = cursor;
    };
  }, [dragging]);
  useEffect(() => {
    if (!dragging) return;
    const blur = () => complete.current();
    const release = (event: PointerEvent) => {
      if (drag.current?.pointer === event.pointerId) complete.current(event.clientX);
    };
    const cancel = (event: PointerEvent) => {
      if (drag.current?.pointer === event.pointerId) complete.current();
    };
    const key = (event: KeyboardEvent) => {
      if (event.key === "Escape") {
        event.preventDefault();
        complete.current();
      }
    };
    window.addEventListener("blur", blur);
    window.addEventListener("keydown", key);
    window.addEventListener("pointerup", release, true);
    window.addEventListener("pointercancel", cancel, true);
    return () => {
      window.removeEventListener("blur", blur);
      window.removeEventListener("keydown", key);
      window.removeEventListener("pointerup", release, true);
      window.removeEventListener("pointercancel", cancel, true);
    };
  }, [dragging]);

  return (
    <>
      {dragging &&
        createPortal(
          <div aria-hidden="true" className="fixed inset-0 z-50 cursor-col-resize" />,
          document.body,
        )}
      {/* biome-ignore lint/a11y/useSemanticElements: this is an interactive window splitter, not a document rule. */}
      <div
        ref={element}
        role="separator"
        tabIndex={0}
        aria-label={label}
        aria-controls={controls}
        aria-orientation="vertical"
        aria-valuemin={min}
        aria-valuemax={max}
        aria-valuenow={width}
        aria-valuetext={t("common.pixels", { 0: width })}
        title={t("common.dragToResizeDoubleClickOrEnterTo")}
        className={cn(
          "group absolute inset-y-0 z-[60] flex w-3 touch-none cursor-col-resize select-none items-center justify-center outline-none",
          edge === "right" ? "-right-1.5" : "-left-1.5",
          className,
        )}
        onDoubleClick={onReset}
        onPointerDown={(event) => {
          if (event.button !== 0 || event.isPrimary === false || drag.current) return;
          event.preventDefault();
          event.currentTarget.focus({ preventScroll: true });
          event.currentTarget.setPointerCapture(event.pointerId);
          drag.current = {
            pointer: event.pointerId,
            x: event.clientX,
            start: width,
          };
          setDragging(true);
        }}
        onPointerMove={(event) => {
          const current = drag.current;
          if (!current || current.pointer !== event.pointerId) return;
          onChange(widthAt(current.start, current.x, event.clientX));
        }}
        onPointerUp={(event) => {
          if (drag.current?.pointer === event.pointerId) finish(event.clientX);
        }}
        onPointerCancel={(event) => {
          if (drag.current?.pointer === event.pointerId) finish();
        }}
        onLostPointerCapture={(event) => {
          if (drag.current?.pointer === event.pointerId) finish();
        }}
        onKeyDown={(event) => {
          if (drag.current) return;
          const step = event.shiftKey ? 64 : 16;
          if (event.key === "Enter") {
            event.preventDefault();
            onReset();
            return;
          }
          const value =
            event.key === "ArrowLeft"
              ? width - step * direction
              : event.key === "ArrowRight"
                ? width + step * direction
                : event.key === "Home"
                  ? min
                  : event.key === "End"
                    ? max
                    : undefined;
          if (value === undefined) return;
          event.preventDefault();
          onCommit(clamp(value));
        }}
      >
        <span
          className={cn(
            "h-full w-0.5 transition-colors group-hover:bg-primary/50 group-focus-visible:bg-primary",
            dragging && "bg-primary",
          )}
        />
      </div>
    </>
  );
}
