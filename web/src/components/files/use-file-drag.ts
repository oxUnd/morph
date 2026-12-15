import { type PointerEvent as ReactPointerEvent, useEffect, useRef } from "react";
import { msg } from "@/i18n";
import { useCanvas } from "@/lib/canvas-context";
import type { FileTarget, ManagedFile } from "@/lib/files";
import { type FileOperations, identity } from "./use-file-operations";

export function useFileDrag(
  op: FileOperations | undefined,
  entries: ManagedFile[],
  columns: number,
  rowHeight: number,
  gap: number,
) {
  const canvas = useCanvas();
  const stop = useRef<(() => void) | null>(null);
  const ignore = useRef(false);
  useEffect(() => () => stop.current?.(), []);
  function start(e: ReactPointerEvent<HTMLFieldSetElement>) {
    ignore.current = false;
    if (!op || e.button !== 0 || e.isPrimary === false || op.busy || op.selectRest) return;
    const list = e.currentTarget;
    const target = e.target as Element;
    if (
      target.closest("button:not([data-file-row])") ||
      e.clientX >= list.getBoundingClientRect().left + list.clientWidth
    )
      return;
    const row = target.closest<HTMLElement>("[data-file-row]");
    const source = row ? entries[Number(row.dataset.fileIndex)] : undefined;
    const touch = e.pointerType === "touch";
    const toggle = e.ctrlKey || e.metaKey;
    const selected = source && op.keys.has(identity(source));
    const files =
      source && !toggle && !e.shiftKey && (selected || target.closest("[data-handle]") || e.altKey)
        ? selected
          ? op.selection
          : [source]
        : null;
    const canvasFiles = files?.filter((file) => file.type === "file") ?? [];
    const pointer = e.pointerId;
    const x = e.clientX,
      y = e.clientY,
      origin = y + list.scrollTop;
    let current = e.nativeEvent,
      frame = 0,
      held = false,
      moving = false,
      drop: HTMLElement | null = null,
      to: FileTarget | null = null;
    const ghost = document.createElement("div");
    ghost.className =
      "fixed z-[100] pointer-events-none " +
      (files
        ? "rounded-md bg-primary px-3 py-1.5 text-xs text-primary-foreground shadow-lg"
        : "border border-primary bg-primary/10");
    const hold =
      touch && source
        ? setTimeout(() => {
            held = true;
            ignore.current = true;
            op.setMulti(true);
            if (!selected) op.choose(source, false, true);
          }, 480)
        : undefined;
    function draw() {
      const r = list.getBoundingClientRect();
      const left = r.left + 9,
        top = r.top + 2;
      const cx = current.clientX,
        cy = current.clientY;
      const delta =
        files && (cx < r.left || cx > r.right)
          ? 0
          : Math.max(
              -18,
              Math.min(18, Math.max(0, cy - r.bottom + 32) - Math.max(0, r.top + 32 - cy)),
            );
      if (delta) list.scrollTop += delta;
      if (files) {
        drop?.classList.remove("ring-2", "ring-primary");
        const hit = document.elementFromPoint(cx, cy);
        const board = canvasFiles.length ? canvas?.fileDrop?.current?.element : undefined;
        const overCanvas = board?.contains(hit) ? board : null;
        drop = overCanvas ?? hit?.closest<HTMLElement>("[data-drop]") ?? null;
        to = drop?.dataset.drop ? JSON.parse(drop.dataset.drop) : null;
        if (to && files.some((file) => to && identity(file) === identity(to))) to = null;
        if (to || overCanvas) drop?.classList.add("ring-2", "ring-primary");
        ghost.textContent = overCanvas
          ? `${msg("common.addToCanvas")} · ${canvasFiles.length}`
          : `${msg(current.altKey ? "manager.copy" : "manager.move")} · ${files.length}`;
        ghost.style.left = `${Math.min(innerWidth - 110, cx + 12)}px`;
        ghost.style.top = `${Math.min(innerHeight - 38, cy + 12)}px`;
      } else {
        const end = Math.min(r.bottom, Math.max(r.top, cy));
        const a = Math.min(origin - list.scrollTop, end),
          b = Math.max(origin - list.scrollTop, end);
        const lo = Math.min(x, cx),
          hi = Math.max(x, cx);
        const startRow = Math.max(0, Math.floor((a - top + list.scrollTop) / (rowHeight + gap)));
        const endRow = Math.min(
          Math.floor((b - top + list.scrollTop) / (rowHeight + gap)),
          Math.ceil(entries.length / columns) - 1,
        );
        const next = new Set(toggle || e.shiftKey || op?.multi ? op?.keys : []);
        const gutter = gap ? 8 : 0;
        const width = (list.clientWidth - 18 + gutter) / columns;
        for (let line = startRow; line <= endRow; line++)
          for (let col = 0; col < columns; col++) {
            const item = entries[line * columns + col];
            if (
              !item ||
              hi < left + col * width ||
              lo > left + (col + 1) * width - gutter ||
              a > top - list.scrollTop + line * (rowHeight + gap) + rowHeight
            )
              continue;
            const key = identity(item);
            if (toggle && next.has(key)) next.delete(key);
            else next.add(key);
          }
        op?.setKeys(next);
        Object.assign(ghost.style, {
          left: `${lo}px`,
          width: `${hi - lo}px`,
          top: `${Math.max(a, r.top)}px`,
          height: `${Math.max(0, Math.min(r.bottom, b) - Math.max(a, r.top))}px`,
        });
      }
      frame = delta ? requestAnimationFrame(draw) : 0;
    }
    function move(event: PointerEvent) {
      if (
        event.pointerId !== pointer ||
        (!moving && Math.hypot(event.clientX - x, event.clientY - y) < 5)
      )
        return;
      clearTimeout(hold);
      if (touch) return;
      current = event;
      if (!moving) {
        moving = true;
        ignore.current = true;
        document.body.append(ghost);
        list.setPointerCapture(pointer);
        if (files && source && !selected) op?.choose(source);
      }
      if (!frame) frame = requestAnimationFrame(draw);
    }
    function finish(cancel: boolean) {
      clearTimeout(hold);
      if (moving && !cancel) {
        cancelAnimationFrame(frame);
        draw();
      }
      cancelAnimationFrame(frame);
      ghost.remove();
      drop?.classList.remove("ring-2", "ring-primary");
      if (list.hasPointerCapture(pointer)) list.releasePointerCapture(pointer);
      if (cancel && (moving || held) && op) op.setKeys(op.keys);
      if (!cancel && moving && files) {
        const board = canvas?.fileDrop?.current;
        if (board && drop === board.element && canvasFiles.length)
          board.drop(canvasFiles, current.clientX, current.clientY);
        else if (to) void op?.transfer(to, { files, move: !current.altKey });
      }
      if (!cancel && !moving && !source && !toggle && !held) op?.setKeys(new Set());
      window.removeEventListener("pointermove", move);
      window.removeEventListener("pointerup", up);
      window.removeEventListener("pointercancel", cancelDrag);
      window.removeEventListener("blur", cancelDrag);
      window.removeEventListener("keydown", handleEscape, true);
      stop.current = null;
    }
    function up(event: PointerEvent) {
      if (event.pointerId === pointer) {
        current = event;
        finish(false);
      }
    }
    function cancelDrag() {
      finish(true);
    }
    function handleEscape(event: KeyboardEvent) {
      if (event.key === "Escape") {
        event.stopPropagation();
        cancelDrag();
      }
    }
    stop.current = cancelDrag;
    window.addEventListener("pointermove", move);
    window.addEventListener("pointerup", up);
    window.addEventListener("pointercancel", cancelDrag);
    window.addEventListener("blur", cancelDrag);
    window.addEventListener("keydown", handleEscape, true);
  }
  return { start, ignore };
}
