import { useQuery } from "@tanstack/react-query";
import { useCallback, useEffect, useRef, useState, useSyncExternalStore } from "react";
import { api, isApiError } from "@/lib/api";
import { getAuthSnapshot } from "@/lib/auth";
import type { Point } from "@/lib/canvas";
import type { CanvasLive } from "@/lib/canvas-live";
import type { CanvasPresence, CanvasResource } from "@/lib/canvas-resources";
import type { Peer } from "@/lib/canvas-wire";

const none: Peer[] = [];
const noPeers = () => none;
const noop = () => () => {};
export function useCanvasPresence(
  sessionId: string,
  enabled: boolean,
  selected: string[],
  live?: CanvasLive | null,
  operations = false,
) {
  const online = useSyncExternalStore(live?.subscribe ?? noop, live?.getPeers ?? noPeers);
  const fallback = enabled && !live && !operations;
  const drag = useRef<CanvasPresence["drag"]>(undefined);
  const [id] = useState(() => `presence:${crypto.randomUUID()}`);
  const cursor = useRef<Point | undefined>(undefined);
  const selection = useRef(selected);
  selection.current = selected;
  const send = useCallback(() => {
    if (!enabled || !live) return;
    live.awareness(
      document.visibilityState === "hidden"
        ? null
        : {
            selected: selection.current.slice(0, 100),
            cursor: cursor.current,
            drag: drag.current,
          },
    );
  }, [enabled, live]);
  const onDrag = useCallback(
    (items: CanvasPresence["drag"]) => {
      drag.current = items;
      send();
    },
    [send],
  );
  const selectionKey = JSON.stringify(selected);
  useEffect(() => {
    if (!live) return;
    if (selectionKey) send();
    document.addEventListener("visibilitychange", send);
    return () => document.removeEventListener("visibilitychange", send);
  }, [live, send, selectionKey]);
  const onCursor = useCallback(
    (point: Point) => {
      if (Math.abs(point.x) > 100000 || Math.abs(point.y) > 100000) return;
      cursor.current = point;
      send();
    },
    [send],
  );
  const peers = useQuery({
    queryKey: ["canvas-presence", sessionId],
    queryFn: () => api.canvasResources<CanvasPresence>(sessionId, "presence"),
    enabled: fallback,
    refetchInterval: fallback ? 1500 : false,
    retry: false,
    gcTime: 0,
  });
  useEffect(() => {
    if (!fallback) return;
    let revision = "0";
    let disposed = false;
    let pending = false;
    const publish = async () => {
      if (pending || disposed || document.visibilityState === "hidden") return;
      pending = true;
      try {
        const result = await api.putCanvasResource(sessionId, "presence", id, revision, {
          selected: selection.current.slice(0, 100),
          ...(cursor.current ? { cursor: cursor.current } : {}),
        });
        revision = result.revision;
        if (disposed)
          void api.removeCanvasResource(sessionId, "presence", id, revision).catch(() => {});
      } catch (error) {
        if (!disposed && isApiError(error) && error.status === 409) {
          // A peer may have pruned this tab, or the previous acknowledgement was lost.
          try {
            revision = (await api.canvasResource(sessionId, "presence", id)).revision;
          } catch (lookup) {
            if (isApiError(lookup) && lookup.status === 404) revision = "0";
          }
        }
      } finally {
        pending = false;
      }
    };
    void publish();
    document.addEventListener("visibilitychange", publish);
    const timer = setInterval(() => void publish(), 1500);
    return () => {
      disposed = true;
      clearInterval(timer);
      document.removeEventListener("visibilitychange", publish);
      if (revision !== "0")
        void api.removeCanvasResource(sessionId, "presence", id, revision).catch(() => {});
    };
  }, [sessionId, fallback, id]);
  const latest = new Map<string, CanvasResource<CanvasPresence>>();
  const username = getAuthSnapshot().username;
  if (enabled) {
    for (const item of live ? online : (peers.data?.items ?? [])) {
      if (item.id === id || item.value.username === username) continue;
      const previous = latest.get(item.author);
      if (!previous || previous.updated_at < item.updated_at) latest.set(item.author, item);
    }
  }
  return { peers: Array.from(latest.values()), onCursor, onDrag };
}
