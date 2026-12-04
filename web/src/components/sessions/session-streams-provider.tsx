import { useQueryClient } from "@tanstack/react-query";
import { type ReactNode, useEffect, useRef, useState } from "react";
import { queryKeys } from "@/lib/query-keys";
import { SessionStreamContext } from "@/lib/session-stream-context";
import { SessionStreams } from "@/lib/session-streams";

export function SessionStreamsProvider({ children }: { children: ReactNode }) {
  const client = useQueryClient();
  const [streams] = useState(
    () =>
      new SessionStreams((id) => {
        void client.invalidateQueries({ queryKey: queryKeys.messages(id) });
        void client.invalidateQueries({ queryKey: queryKeys.sessions });
      }),
  );
  const disposal = useRef<ReturnType<typeof setTimeout> | null>(null);
  useEffect(() => {
    if (disposal.current) clearTimeout(disposal.current);
    // React StrictMode reconnects effects before this disposal runs.
    return () => {
      disposal.current = setTimeout(streams.dispose, 0);
    };
  }, [streams]);
  return <SessionStreamContext.Provider value={streams}>{children}</SessionStreamContext.Provider>;
}
