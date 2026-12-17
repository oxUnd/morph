import { useInfiniteQuery, useQuery, useQueryClient } from "@tanstack/react-query";
import { useContext, useMemo } from "react";
import { api } from "@/lib/api";
import type { FileRoot, ManagedFile } from "@/lib/files";
import { listSessionFiles, type SessionFilesCursor } from "@/lib/session-files";
import { SessionStreamContext } from "@/lib/session-stream-context";

type Cursor =
  | { session: SessionFilesCursor }
  | { uploads: number; artifacts: number }
  | { offset: number; snapshot?: string };
interface FilePage {
  items: ManagedFile[];
  total?: number;
  version?: string;
  next: Cursor | null;
}

export function useFilePages(
  sessionId: string,
  location: "session" | "mentions" | FileRoot,
  root: FileRoot,
  path: string,
  enabled: boolean,
  newest = false,
) {
  const streams = useContext(SessionStreamContext);
  const client = useQueryClient();
  const key =
    location === "session"
      ? ["session-files", sessionId]
      : location === "mentions"
        ? ["session-files", sessionId, "mentions"]
        : ["files", sessionId, root, path, newest];

  async function load(cursor: Cursor | null, signal: AbortSignal): Promise<FilePage> {
    if (location === "mentions") {
      const page = await api.listMentionFiles(
        sessionId,
        cursor && "uploads" in cursor ? cursor : undefined,
        signal,
      );
      return {
        items: page.items,
        next: page.has_more ? { uploads: page.uploads, artifacts: page.artifacts } : null,
      };
    }
    if (location === "session") {
      const page = await listSessionFiles(
        sessionId,
        streams?.get(sessionId).getSnapshot(),
        signal,
        cursor && "session" in cursor ? cursor.session : undefined,
      );
      return { items: page.items, next: page.next ? { session: page.next } : null };
    }
    const page = await api.listFiles(
      sessionId,
      {
        root,
        path,
        ...(newest ? { newest } : {}),
        ...(cursor && "offset" in cursor && cursor.snapshot ? { snapshot: cursor.snapshot } : {}),
      },
      cursor && "offset" in cursor ? cursor.offset : 0,
      signal,
    );
    return {
      items: page.items,
      total: page.total,
      version: page.version,
      next: page.has_more ? { offset: page.offset + page.limit, snapshot: page.version } : null,
    };
  }
  const head = useQuery({
    queryKey: key,
    queryFn: ({ signal }) => load(null, signal),
    enabled,
    staleTime: 2000,
    retry: false,
    gcTime: 30_000,
  });
  const tailKey = [
    "file-pages",
    ...key,
    location === "mentions" ? head.dataUpdatedAt : head.data?.version,
  ];
  const tail = useInfiniteQuery({
    queryKey: tailKey,
    queryFn: ({ signal, pageParam }) => load(pageParam, signal),
    initialPageParam: head.data?.next ?? null,
    getNextPageParam: (page) => page.next ?? undefined,
    enabled: false,
    retry: false,
    staleTime: Infinity,
    gcTime: 30_000,
  });
  const entries = useMemo(() => {
    const files = new Map<string, ManagedFile>();
    for (const page of [head.data, ...(tail.data?.pages ?? [])]) {
      for (const file of page?.items ?? []) {
        const identity = `${file.root}:${file.path}`;
        if (!files.has(identity)) files.set(identity, file);
      }
    }
    return [...files.values()];
  }, [head.data, tail.data]);
  const next = tail.data?.pages.at(-1)?.next ?? (tail.data ? null : head.data?.next);
  async function refresh() {
    await client.resetQueries({ queryKey: tailKey, exact: true });
    await head.refetch();
  }
  return {
    entries,
    total: head.data?.total,
    hasMore: !!next,
    isPending: head.isPending,
    isSuccess: head.isSuccess,
    isFetching: head.isFetching || tail.isFetching,
    isFetchingNextPage: tail.isFetching,
    error: head.error ?? tail.error,
    refresh,
    loadMore: tail.fetchNextPage,
  };
}
