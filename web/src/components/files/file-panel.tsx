import { useInfiniteQuery } from "@tanstack/react-query";
import { ArrowLeft, ChevronRight, File, Folder, RefreshCw, X } from "lucide-react";
import { useCallback, useId, useState } from "react";
import { Button } from "@/components/ui/button";
import { Skeleton } from "@/components/ui/skeleton";
import { api, errorMessage } from "@/lib/api";
import type { FileReference, FileRoot, ManagedFile } from "@/lib/files";
import { formatBytes } from "@/lib/utils";
import { FilePreview } from "./file-preview";
import { FileTimestamps } from "./file-timestamps";

export function FilePanel({
  sessionId,
  selected,
  onSelect,
  onClose,
}: {
  sessionId: string;
  selected: FileReference | null;
  onSelect: (file: FileReference | null) => void;
  onClose: () => void;
}) {
  const rowId = useId();
  const [root, setRoot] = useState<FileRoot>("workspace");
  const [path, setPath] = useState("");
  const locate = useCallback(
    (file: ManagedFile) => {
      setRoot(file.root);
      setPath(
        file.type === "directory"
          ? file.path
          : file.path.slice(0, Math.max(0, file.path.lastIndexOf("/"))),
      );
      onSelect(file.type === "directory" ? null : file);
    },
    [onSelect],
  );
  const query = useInfiniteQuery({
    queryKey: ["files", sessionId, root, path],
    queryFn: ({ pageParam }) => api.listFiles(sessionId, { root, path }, pageParam),
    initialPageParam: 0,
    getNextPageParam: (page) => (page.has_more ? page.offset + page.limit : undefined),
    enabled: !selected,
    staleTime: 2000,
    retry: false,
  });
  const entries = query.data?.pages.flatMap((page) => page.items) ?? [];
  const name = selected?.path.split("/").at(-1) || "File preview";
  return (
    <aside
      id="file-manager-panel"
      aria-label="File manager"
      className="flex h-full min-h-0 w-full min-w-0 shrink-0 flex-col border-l border-border bg-card"
    >
      <header className="flex min-h-[60px] min-w-0 shrink-0 items-center gap-2 border-b border-border px-4">
        {selected && (
          <Button
            size="icon-sm"
            variant="ghost"
            aria-label="Back to files"
            onClick={() => onSelect(null)}
          >
            <ArrowLeft />
          </Button>
        )}
        <h2 className="min-w-0 flex-1 truncate text-sm font-medium" title={selected?.path}>
          {selected ? name : "Files"}
        </h2>
        {!selected && (
          <Button
            size="icon-sm"
            variant="ghost"
            aria-label="Refresh files"
            disabled={query.isFetching}
            onClick={() => void query.refetch()}
          >
            <RefreshCw className={query.isFetching ? "animate-spin" : ""} />
          </Button>
        )}
        <Button size="icon-sm" variant="ghost" aria-label="Close files" onClick={onClose}>
          <X />
        </Button>
      </header>
      {selected ? (
        <FilePreview
          key={`${selected.root}:${selected.path}:${selected.artifact}`}
          sessionId={sessionId}
          reference={selected}
          onLocation={locate}
        />
      ) : (
        <>
          <fieldset
            className="flex gap-1 border-b border-border px-3 py-2"
            aria-label="File location"
          >
            {(["workspace", "output"] as const).map((location) => (
              <Button
                key={location}
                size="sm"
                variant={root === location ? "secondary" : "ghost"}
                aria-pressed={root === location}
                onClick={() => {
                  setRoot(location);
                  setPath("");
                }}
              >
                {location === "workspace" ? "Workspace" : "Outputs"}
              </Button>
            ))}
          </fieldset>
          <nav
            aria-label="File directory"
            className="flex shrink-0 flex-wrap items-center gap-1 border-b border-border px-4 py-2 text-xs"
          >
            <button
              type="button"
              className="rounded px-1 py-1 text-primary hover:underline"
              onClick={() => setPath("")}
            >
              {root === "workspace" ? "Workspace" : "Outputs"}
            </button>
            {path
              .split("/")
              .filter(Boolean)
              .map((part, index, all) => (
                <span
                  key={all.slice(0, index + 1).join("/")}
                  className="inline-flex min-w-0 items-center gap-1"
                >
                  <ChevronRight className="size-3 text-muted-foreground" />
                  <button
                    type="button"
                    className="break-all rounded px-1 py-1 text-primary hover:underline"
                    onClick={() => setPath(all.slice(0, index + 1).join("/"))}
                  >
                    {part}
                  </button>
                </span>
              ))}
          </nav>
          <div className="@container min-h-0 flex-1 overflow-y-auto p-2">
            {query.isPending && (
              <div className="space-y-3 p-3" role="status" aria-label="Loading files">
                <Skeleton className="h-4 w-3/4" />
                <Skeleton className="h-4 w-1/2" />
              </div>
            )}
            {query.isError && (
              <div role="alert" className="p-3 text-sm">
                <p className="text-destructive">
                  Could not load files: {errorMessage(query.error)}
                </p>
                <Button
                  size="sm"
                  variant="outline"
                  className="mt-3"
                  onClick={() => void query.refetch()}
                >
                  Retry
                </Button>
              </div>
            )}
            {query.isSuccess && !entries.length && (
              <p className="p-3 text-sm text-muted-foreground">
                This folder is empty. Files created by Morph will appear here.
              </p>
            )}
            {entries.map((entry) => (
              <button
                key={entry.path}
                type="button"
                aria-label={entry.name}
                aria-describedby={`${rowId}-${encodeURIComponent(entry.path)}`}
                title={entry.name}
                className="grid w-full grid-cols-[minmax(0,1fr)_4rem] items-center gap-x-3 gap-y-1 rounded px-3 py-2.5 text-left text-sm hover:bg-muted focus-visible:outline-2 focus-visible:outline-ring @min-[520px]:grid-cols-[minmax(0,1fr)_auto_4rem]"
                onClick={() => (entry.type === "directory" ? setPath(entry.path) : onSelect(entry))}
              >
                <span className="col-start-1 row-start-1 flex min-w-0 items-center gap-3">
                  {entry.type === "directory" ? (
                    <Folder className="size-4 shrink-0 text-muted-foreground" />
                  ) : (
                    <File className="size-4 shrink-0 text-muted-foreground" />
                  )}
                  <span className="min-w-0 break-all">{entry.name}</span>
                </span>
                <FileTimestamps id={`${rowId}-${encodeURIComponent(entry.path)}`} file={entry} />
                <span className="col-start-2 row-start-1 justify-self-end text-xs tabular-nums text-muted-foreground @min-[520px]:col-start-3">
                  {entry.type === "file" ? (
                    formatBytes(entry.size_bytes)
                  ) : (
                    <ChevronRight className="size-3.5" />
                  )}
                </span>
              </button>
            ))}
            {query.hasNextPage && (
              <Button
                size="sm"
                variant="outline"
                className="m-3"
                disabled={query.isFetchingNextPage}
                onClick={() => void query.fetchNextPage()}
              >
                Load more files
              </Button>
            )}
          </div>
        </>
      )}
    </aside>
  );
}
