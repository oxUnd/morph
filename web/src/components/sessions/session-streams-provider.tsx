import { useQueryClient } from "@tanstack/react-query";
import { type ReactNode, useEffect, useRef, useState } from "react";
import { queryKeys } from "@/lib/query-keys";
import { SessionStreamContext } from "@/lib/session-stream-context";
import { SessionStreams } from "@/lib/session-streams";

export function SessionStreamsProvider({ children }: { children: ReactNode }) {
  const client = useQueryClient();
  const fileRefreshes = useRef(new Map<string, ReturnType<typeof setTimeout>>());
  const [streams] = useState(() => {
    const refreshFiles = (id: string) => {
      const previous = fileRefreshes.current.get(id);
      if (previous) clearTimeout(previous);
      fileRefreshes.current.set(
        id,
        setTimeout(() => {
          fileRefreshes.current.delete(id);
          void client
            .cancelQueries({ queryKey: ["session-files", id] })
            .then(() => client.invalidateQueries({ queryKey: ["session-files", id] }));
          void client.invalidateQueries({ queryKey: ["files"] });
        }, 100),
      );
    };
    return new SessionStreams((id) => {
      void client.invalidateQueries({ queryKey: queryKeys.messages(id) });
      void client.invalidateQueries({ queryKey: queryKeys.sessions });
      refreshFiles(id);
    }, refreshFiles);
  });
  const disposal = useRef<ReturnType<typeof setTimeout> | null>(null);
  useEffect(() => {
    if (disposal.current) clearTimeout(disposal.current);
    document.addEventListener("visibilitychange", streams.visibilityChanged);
    // React StrictMode reconnects effects before this disposal runs.
    return () => {
      document.removeEventListener("visibilitychange", streams.visibilityChanged);
      disposal.current = setTimeout(() => {
        for (const timer of fileRefreshes.current.values()) clearTimeout(timer);
        fileRefreshes.current.clear();
        streams.dispose();
      }, 0);
    };
  }, [streams]);
  return <SessionStreamContext.Provider value={streams}>{children}</SessionStreamContext.Provider>;
}
