import { type InfiniteData, useInfiniteQuery } from "@tanstack/react-query";
import { api } from "@/lib/api";
import { queryKeys } from "@/lib/query-keys";
import type { SessionListResponse, SessionSummary } from "@/types/api";

export function sessionTime(session: SessionSummary) {
  const time = session.updated_at || session.created_at;
  return time > 1e12 ? time : time * 1000;
}

function orderedSessions({ pages }: InfiniteData<SessionListResponse>) {
  // A conversation can move to an earlier page while the next page is loading.
  const sessions = new Map<string, SessionSummary>();
  for (const page of pages) {
    for (const session of page.items) {
      const previous = sessions.get(session.id);
      if (!previous || sessionTime(previous) < sessionTime(session)) {
        sessions.set(session.id, session);
      }
    }
  }
  return [...sessions.values()].sort((a, b) => sessionTime(b) - sessionTime(a));
}

export function useSessionList(search = "", enabled = true) {
  return useInfiniteQuery({
    queryKey: search ? [...queryKeys.sessions, "search", search] : queryKeys.sessions,
    enabled,
    initialPageParam: 0,
    queryFn: ({ pageParam, signal }) => api.listSessions(pageParam, signal, search),
    getNextPageParam: (page) =>
      page.has_more && page.items.length ? page.offset + page.items.length : undefined,
    select: orderedSessions,
    staleTime: 10_000,
  });
}
