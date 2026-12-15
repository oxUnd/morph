import { useCallback, useState } from "react";

// Session workspaces are keyed by session ID. A null key keeps shared views temporary.
export function usePanelPreference(key: string | null, initial = false) {
  const [value, setValue] = useState(() => {
    try {
      const saved = key && localStorage.getItem(key);
      if (saved === "true" || saved === "false") return saved === "true";
    } catch {
      // Keep the panel usable without browser storage.
    }
    return initial;
  });
  const update = useCallback(
    (next: boolean) => {
      setValue(next);
      if (!key) return;
      try {
        localStorage.setItem(key, String(next));
      } catch {
        // The change still applies for this visit.
      }
    },
    [key],
  );
  return [value, update] as const;
}
