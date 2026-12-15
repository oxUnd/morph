import { type RefObject, useCallback, useLayoutEffect, useState } from "react";

export type PanelName = "sessions" | "files" | "chat";

const sizes = {
  sessions: { defaultWidth: 220, min: 200, max: 480 },
  files: { defaultWidth: 410, min: 330, max: 1000 },
  chat: { defaultWidth: 440, min: 340, max: 1600 },
} as const;

export function usePanelWidth(name: PanelName, container: RefObject<HTMLDivElement | null>) {
  const config = sizes[name];
  const storageKey = `morph.panel-width.${name}`;
  const [preferred, setPreferred] = useState(() => {
    try {
      const saved = localStorage.getItem(storageKey);
      const value = saved === null ? Number.NaN : Number(saved);
      if (Number.isFinite(value) && value > 0)
        return Math.max(config.min, Math.min(config.max, value));
    } catch {
      // Panel resizing remains available when browser storage is blocked.
    }
    return null;
  });
  const [defaultWidth, setDefaultWidth] = useState<number>(config.defaultWidth);
  const [draft, setDraft] = useState<number | null>(null);
  const [maximum, setMaximum] = useState<number>(config.max);
  useLayoutEffect(() => {
    const measure = () => {
      const available = container.current?.getBoundingClientRect().width || window.innerWidth;
      const reserve =
        name === "chat"
          ? 420
          : name === "files"
            ? Math.max(320, available * 0.35)
            : available >= 1024
              ? 640
              : 360;
      setMaximum(Math.max(config.min, Math.min(config.max, Math.floor(available - reserve))));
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
  }, [container, config, name]);

  const clamp = useCallback(
    (value: number) => Math.round(Math.max(config.min, Math.min(maximum, value))),
    [config.min, maximum],
  );
  const change = useCallback((value: number) => setDraft(clamp(value)), [clamp]);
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
    min: config.min,
    max: maximum,
    change,
    commit,
    cancel,
    reset,
  };
}
