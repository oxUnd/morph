import { useQuery } from "@tanstack/react-query";
import { useCallback, useEffect, useRef, useState } from "react";
import { api } from "@/lib/api";
import type { Point } from "@/lib/canvas";
import type { CanvasPresence, CanvasResource } from "@/lib/canvas-resources";

export function useCanvasPresence(sessionId: string, enabled: boolean, selected: string[]) {
  const [id] = useState(() => `presence:${crypto.randomUUID()}`);
  const revision = useRef("0");
  const cursor = useRef<Point | undefined>(undefined);
  const selection = useRef(selected);
  selection.current = selected;
  const onCursor = useCallback((point: Point) => {
    cursor.current = point;
  }, []);
  const peers = useQuery({
    queryKey: ["canvas-presence", sessionId],
    queryFn: () => api.canvasResources<CanvasPresence>(sessionId, "presence"),
    enabled,
    refetchInterval: enabled ? 1500 : false,
    retry: false,
    gcTime: 0,
  });
  useEffect(() => {
    if (!enabled) return;
    let disposed = false;
    let pending = false;
    const publish = async () => {
      if (pending || disposed || document.visibilityState === "hidden") return;
      pending = true;
      try {
        const result = await api.putCanvasResource(sessionId, "presence", id, revision.current, {
          selected: selection.current.slice(0, 100),
          ...(cursor.current ? { cursor: cursor.current } : {}),
        });
        revision.current = result.revision;
        if (disposed)
          void api
            .removeCanvasResource(sessionId, "presence", id, revision.current)
            .catch(() => {});
      } catch {
        /* Presence expires if a connection or membership is unavailable. */
      } finally {
        pending = false;
      }
    };
    void publish();
    const timer = setInterval(() => void publish(), 1500);
    return () => {
      disposed = true;
      clearInterval(timer);
      if (revision.current !== "0")
        void api.removeCanvasResource(sessionId, "presence", id, revision.current).catch(() => {});
    };
  }, [sessionId, enabled, id]);
  return {
    peers: (peers.data?.items ?? []).filter(
      (item): item is CanvasResource<CanvasPresence> => item.id !== id,
    ),
    onCursor,
  };
}
