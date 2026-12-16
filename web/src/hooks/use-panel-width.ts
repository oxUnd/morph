import { createContext, type RefObject, useCallback, useLayoutEffect, useState } from "react";

export type PanelName = "sessions" | "files" | "chat";

const sizes = {
  sessions: { defaultWidth: 220, min: 200 },
  files: { defaultWidth: 410, min: 330 },
  chat: { defaultWidth: 440, min: 340 },
} as const;
const canvasMinimum = 420;

export interface WorkspacePanes {
  files: boolean;
  canvas: boolean;
}
export const WorkspacePanesContext = createContext<((panes: WorkspacePanes | null) => void) | null>(
  null,
);
export const ChatToggleTargetContext = createContext<HTMLDivElement | null>(null);

export function usePanelWidth(
  name: PanelName,
  container: RefObject<HTMLDivElement | null>,
  panes?: WorkspacePanes | null,
) {
  const config = sizes[name];
  // Below the Chat + Canvas breakpoint only Canvas remains alongside Files.
  const adjacent = name === "chat" || panes?.canvas ? canvasMinimum : sizes.chat.min;
  const filesOpen = name === "sessions" && !!panes?.files;
  const storageKey = `morph.panel-width.${name}`;
  const [preferred, setPreferred] = useState(() => {
    try {
      const saved = localStorage.getItem(storageKey);
      const value = saved === null ? Number.NaN : Number(saved);
      if (Number.isFinite(value) && value > 0) return Math.max(config.min, value);
    } catch {
      // Panel resizing remains available when browser storage is blocked.
    }
    return null;
  });
  const [defaultWidth, setDefaultWidth] = useState<number>(config.defaultWidth);
  const [draft, setDraft] = useState<number | null>(null);
  const [room, setRoom] = useState(0);
  const maximum = Math.max(config.min, room);
  useLayoutEffect(() => {
    const measure = () => {
      const available = container.current?.getBoundingClientRect().width || window.innerWidth;
      const reserve =
        adjacent +
        (filesOpen && window.matchMedia("(min-width: 64rem)").matches ? sizes.files.min : 0);
      setRoom(Math.floor(available - reserve));
      setDefaultWidth(name === "chat" ? Math.round(available * 0.4) : config.defaultWidth);
    };
    measure();
    const observer = typeof ResizeObserver === "undefined" ? null : new ResizeObserver(measure);
    if (container.current) observer?.observe(container.current);
    window.addEventListener("resize", measure);
    return () => {
      observer?.disconnect();
      window.removeEventListener("resize", measure);
    };
  }, [container, config, name, adjacent, filesOpen]);

  const clamp = useCallback(
    (value: number) => Math.round(Math.max(config.min, Math.min(maximum, value))),
    [config.min, maximum],
  );
  const cancel = useCallback(() => setDraft(null), []);
  const commit = useCallback(
    (value: number) => {
      const width = clamp(value);
      setPreferred(width);
      setDraft(null);
      try {
        localStorage.setItem(storageKey, String(width));
      } catch {
        /* Best-effort preference. */
      }
    },
    [clamp, storageKey],
  );
  const reset = useCallback(() => {
    setPreferred(null);
    setDraft(null);
    try {
      localStorage.removeItem(storageKey);
    } catch {
      /* Best-effort preference. */
    }
  }, [storageKey]);

  return {
    width: clamp(draft ?? preferred ?? defaultWidth),
    collapsing: draft === 0,
    fits: room >= config.min,
    min: config.min,
    max: maximum,
    change: setDraft,
    commit,
    cancel,
    reset,
  };
}
