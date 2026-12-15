import { useCallback, useLayoutEffect, useRef, useState } from "react";
import { CANVAS_ZOOM_MAX, CANVAS_ZOOM_MIN, type Viewport } from "@/lib/canvas";

function readView(key: string): Viewport | null {
  try {
    const { x, y, zoom } = JSON.parse(localStorage.getItem(key) ?? "{}");
    if (
      Number.isFinite(x) &&
      Number.isFinite(y) &&
      Number.isFinite(zoom) &&
      zoom >= CANVAS_ZOOM_MIN &&
      zoom <= CANVAS_ZOOM_MAX
    )
      return { x, y, zoom };
  } catch {
    // Storage may be blocked or contain an invalid preference.
  }
  return null;
}

// CanvasWorkspace is keyed by session. Camera changes are local preferences,
// independent of document edits, undo history and collaboration.
export function useCanvasView(sessionId: string) {
  const key = `morph.canvas.view.${sessionId}`;
  const [saved] = useState(() => readView(key));
  const [view, setView] = useState<Viewport>(saved ?? { x: 48, y: 48, zoom: 1 });
  const initial = useRef(view);
  const pending = useRef<Viewport | null>(null);
  const flush = useCallback(() => {
    if (!pending.current) return;
    try {
      localStorage.setItem(key, JSON.stringify(pending.current));
    } catch {
      // A full or unavailable storage area must not interrupt navigation.
    }
    pending.current = null;
  }, [key]);
  useLayoutEffect(() => {
    window.addEventListener("pagehide", flush);
    return () => {
      window.removeEventListener("pagehide", flush);
      flush();
    };
  }, [flush]);
  useLayoutEffect(() => {
    if (view === initial.current) return;
    pending.current = view;
    const timer = window.setTimeout(flush, 250);
    return () => window.clearTimeout(timer);
  }, [view, flush]);
  return { view, setView, restored: saved !== null };
}
