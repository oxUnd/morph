import { ArrowLeft, ChevronRight, List, ListVideo, RefreshCw, X } from "lucide-react";
import { useCallback, useState } from "react";
import { Button } from "@/components/ui/button";
import { Skeleton } from "@/components/ui/skeleton";
import { useFilePages } from "@/hooks/use-file-pages";
import { errorMessage } from "@/lib/api";
import type { FileReference, FileRoot, ManagedFile } from "@/lib/files";
import { FileList } from "./file-list";
import { FilePreview } from "./file-preview";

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
  const [location, setLocation] = useState<"session" | FileRoot>("session");
  const [root, setRoot] = useState<FileRoot>("workspace");
  const [path, setPath] = useState("");
  const [layout, setLayout] = useState<"list" | "thumbnails">(() => {
    try {
      if (localStorage.getItem("morph.files.layout") === "thumbnails") return "thumbnails";
    } catch {
      /* Browser storage is optional. */
    }
    return "list";
  });
  function changeLayout(value: "list" | "thumbnails") {
    setLayout(value);
    try {
      localStorage.setItem("morph.files.layout", value);
    } catch {
      /* Best-effort preference. */
    }
  }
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
  const query = useFilePages(sessionId, location, root, path, !selected);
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
            onClick={() => void query.refresh()}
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
          <div className="flex flex-wrap items-center gap-2 border-b border-border px-3 py-2">
            <fieldset className="flex min-w-0 flex-wrap gap-1" aria-label="File location">
              {(["session", "workspace", "output"] as const).map((scope) => (
                <Button
                  key={scope}
                  size="sm"
                  variant={location === scope ? "secondary" : "ghost"}
                  aria-pressed={location === scope}
                  onClick={() => {
                    setLocation(scope);
                    if (scope !== "session") {
                      setRoot(scope);
                      setPath("");
                    }
                  }}
                >
                  {scope === "session"
                    ? "Current session"
                    : scope === "workspace"
                      ? "Workspace"
                      : "Outputs"}
                </Button>
              ))}
            </fieldset>
            <fieldset className="ml-auto flex gap-1" aria-label="File layout">
              <Button
                size="icon-sm"
                variant={layout === "list" ? "secondary" : "ghost"}
                aria-label="List view"
                title="List view"
                aria-pressed={layout === "list"}
                onClick={() => changeLayout("list")}
              >
                <List />
              </Button>
              <Button
                size="icon-sm"
                variant={layout === "thumbnails" ? "secondary" : "ghost"}
                aria-label="Thumbnail list view"
                title="Thumbnail list view"
                aria-pressed={layout === "thumbnails"}
                onClick={() => changeLayout("thumbnails")}
              >
                <ListVideo />
              </Button>
            </fieldset>
          </div>
          {location !== "session" && (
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
          )}
          <FileList
            key={`${location}:${root}:${path}`}
            sessionId={sessionId}
            entries={query.entries}
            layout={layout}
            onSelect={onSelect}
            onDirectory={setPath}
          >
            {query.isPending && (
              <div className="space-y-3 p-3" role="status" aria-label="Loading files">
                <Skeleton className="h-4 w-3/4" />
                <Skeleton className="h-4 w-1/2" />
              </div>
            )}
            {query.error && (
              <div role="alert" className="p-3 text-sm">
                <p className="text-destructive">
                  Could not load files: {errorMessage(query.error)}
                </p>
                <Button
                  size="sm"
                  variant="outline"
                  className="mt-3"
                  onClick={() => void query.refresh()}
                >
                  Retry
                </Button>
              </div>
            )}
            {query.isSuccess && !query.entries.length && (
              <p className="p-3 text-sm text-muted-foreground">
                {location === "session"
                  ? query.hasMore
                    ? "No files in this batch. Load more to check earlier files."
                    : "No files in this conversation yet."
                  : "This folder is empty. Files created by Morph will appear here."}
              </p>
            )}
            {query.hasMore && (
              <Button
                size="sm"
                variant="outline"
                className="m-3"
                disabled={query.isFetchingNextPage}
                onClick={() => void query.loadMore()}
              >
                Load more files
              </Button>
            )}
          </FileList>
        </>
      )}
    </aside>
  );
}
