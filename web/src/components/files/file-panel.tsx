import { ArrowLeft, ChevronDown, File, Grid2X2, List, ListVideo, LoaderCircle } from "lucide-react";
import "./file-browser.css";
import { useCallback, useState } from "react";
import { Button } from "@/components/ui/button";
import { CloseButton } from "@/components/ui/close-button";
import { PanelHeader, PanelTitle } from "@/components/ui/panel-header";
import { Skeleton } from "@/components/ui/skeleton";
import { useFilePages } from "@/hooks/use-file-pages";
import { useMessages } from "@/i18n";
import { errorMessage } from "@/lib/api";
import type { CanvasFileSource, FileReference, FileRoot, ManagedFile } from "@/lib/files";
import { FileList } from "./file-list";
import { FilePreview } from "./file-preview";
import { FileEditRow, FileFooter, FileHistory, FileTools } from "./file-tools";
import { useFileOperations } from "./use-file-operations";

export function FilePanel({
  sessionId,
  selected,
  onSelect,
  onClose,
  canvasFiles,
  canvasFile,
  onCanvasSelect,
}: {
  sessionId: string;
  selected: FileReference | null;
  onSelect: (file: FileReference | null) => void;
  onClose: () => void;
  canvasFiles?: CanvasFileSource[];
  canvasFile?: CanvasFileSource;
  onCanvasSelect?: (source: CanvasFileSource) => void;
}) {
  const t = useMessages();

  const [location, setLocation] = useState<"session" | FileRoot>("session");
  const [root, setRoot] = useState<FileRoot>("workspace");
  const [path, setPath] = useState("");
  const [layout, setLayout] = useState<"list" | "thumbnails" | "grid">(() => {
    try {
      const saved = localStorage.getItem("morph.files.layout");
      if (saved === "list" || saved === "thumbnails" || saved === "grid") return saved;
    } catch {
      /* Browser storage is optional. */
    }
    return "thumbnails";
  });
  function changeLayout(value: "list" | "thumbnails" | "grid") {
    setLayout(value);
    try {
      localStorage.setItem("morph.files.layout", value);
    } catch {
      /* Best-effort preference. */
    }
  }
  const locate = useCallback(
    (file: ManagedFile) => {
      if (canvasFiles) return;
      setRoot(file.root);
      setPath(
        file.type === "directory"
          ? file.path
          : file.path.slice(0, Math.max(0, file.path.lastIndexOf("/"))),
      );
      onSelect(file.type === "directory" ? null : file);
    },
    [onSelect, canvasFiles],
  );
  const query = useFilePages(sessionId, location, root, path, !selected && !canvasFiles, true);
  const op = useFileOperations(
    sessionId,
    query,
    location === "session" ? null : { root, path },
    !selected && !canvasFiles,
    (file) => {
      if (file.type === "directory") setLocation(file.root);
      locate(file);
    },
  );
  const name = selected?.path.split("/").at(-1) || t("common.filePreview");
  return (
    <aside
      id="file-manager-panel"
      data-browser={(!selected && !canvasFiles) || undefined}
      onDragOver={(e) => {
        if (!selected && !canvasFiles && e.dataTransfer.types.includes("Files")) {
          e.preventDefault();
          e.stopPropagation();
          e.dataTransfer.dropEffect = "copy";
          e.currentTarget.dataset.external = "true";
        }
      }}
      onDragLeave={(e) => {
        if (!e.currentTarget.contains(e.relatedTarget as Node | null))
          delete e.currentTarget.dataset.external;
      }}
      onDrop={(e) => {
        delete e.currentTarget.dataset.external;
        if (selected || canvasFiles || !e.dataTransfer.files.length) return;
        e.preventDefault();
        e.stopPropagation();
        const data = (e.target as Element).closest<HTMLElement>("[data-drop]")?.dataset.drop;
        const to = data ? JSON.parse(data) : (op.location ?? { root: "workspace", path: "" });
        op.upload.enqueue(e.dataTransfer.files, to);
        if (!op.location) {
          setLocation(to.root);
          setRoot(to.root);
          setPath(to.path);
        }
      }}
      onKeyDown={(e) => {
        if (selected || canvasFiles) return;
        if (
          path &&
          location !== "session" &&
          ((e.key === "Backspace" && !e.metaKey && !e.ctrlKey) ||
            ((e.metaKey || e.ctrlKey) && e.key === "ArrowUp")) &&
          !(e.target as Element).closest("input,textarea,select")
        ) {
          e.preventDefault();
          setPath(path.split("/").slice(0, -1).join("/"));
          return;
        }
        op.keyboard(e);
      }}
      aria-label={t("common.fileManager")}
      className="data-[external=true]:ring-2 data-[external=true]:ring-inset data-[external=true]:ring-primary flex h-full min-h-0 w-full min-w-0 shrink-0 flex-col border-l border-border bg-card"
    >
      <PanelHeader className="gap-1">
        {selected && (
          <Button
            size="icon-sm"
            variant="ghost"
            aria-label={t("common.backToFiles")}
            onClick={() => onSelect(null)}
          >
            <ArrowLeft />
          </Button>
        )}
        <PanelTitle className="flex-1" title={selected?.path}>
          {selected ? name : canvasFiles ? t("common.canvasFiles") : t("common.files")}
        </PanelTitle>
        {!selected && !canvasFiles && <FileHistory op={op} />}
        <CloseButton aria-label={t("common.closeFiles")} onClick={onClose} />
      </PanelHeader>
      {selected ? (
        <FilePreview
          key={`${selected.root}:${selected.path}:${selected.artifact}`}
          sessionId={sessionId}
          reference={selected}
          onLocation={locate}
          canvasFile={canvasFile}
        />
      ) : canvasFiles ? (
        <div className="min-h-0 flex-1 overflow-auto p-2">
          <p className="px-2 py-3 text-xs text-muted-foreground">
            {t("files.onlyFilesReferencedByThisCanvasAreAvailable")}
          </p>
          {canvasFiles.map((source) => (
            <Button
              key={source.itemId}
              variant="ghost"
              size="sm"
              className="h-auto min-h-10 w-full justify-start text-left"
              onClick={() => onCanvasSelect?.(source)}
            >
              <File className="shrink-0" />
              <span className="truncate">{source.file.name}</span>
            </Button>
          ))}
        </div>
      ) : (
        <>
          <div className="fm-tabs">
            <fieldset className="fm-scopes" aria-label={t("common.fileLocation")}>
              {(["session", "workspace", "output"] as const).map((scope) => (
                <Button
                  key={scope}
                  data-drop={
                    scope === "session" ? undefined : JSON.stringify({ root: scope, path: "" })
                  }
                  size="compact"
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
                    ? t("files.currentSession")
                    : scope === "workspace"
                      ? t("common.workspace")
                      : t("common.outputs")}
                </Button>
              ))}
            </fieldset>
            <fieldset className="fm-views" aria-label={t("common.fileLayout")}>
              <Button
                size="icon-compact"
                variant={layout === "list" ? "secondary" : "ghost"}
                aria-label={t("common.listView")}
                title={t("common.listView")}
                aria-pressed={layout === "list"}
                onClick={() => changeLayout("list")}
              >
                <List />
              </Button>
              <Button
                size="icon-compact"
                variant={layout === "thumbnails" ? "secondary" : "ghost"}
                aria-label={t("files.thumbnailListView")}
                title={t("files.thumbnailListView")}
                aria-pressed={layout === "thumbnails"}
                onClick={() => changeLayout("thumbnails")}
              >
                <ListVideo />
              </Button>
              <Button
                size="icon-compact"
                variant={layout === "grid" ? "secondary" : "ghost"}
                aria-label={t("manager.grid")}
                title={t("manager.grid")}
                aria-pressed={layout === "grid"}
                onClick={() => changeLayout("grid")}
              >
                <Grid2X2 />
              </Button>
            </fieldset>
          </div>
          <FileTools op={op} />
          {location !== "session" && path && (
            <nav aria-label={t("files.fileDirectory")} className="fm-path">
              <button
                type="button"
                data-drop={JSON.stringify({ root, path: path.split("/").slice(0, -1).join("/") })}
                onClick={() => setPath(path.split("/").slice(0, -1).join("/"))}
              >
                <ArrowLeft />
                <span className="fm-name">{t("manager.up", { name: path.split("/").at(-1) })}</span>
              </button>
            </nav>
          )}
          {op.draft && <FileEditRow op={op} draft={op.draft} />}
          <FileList
            key={`${location}:${root}:${path}`}
            sessionId={sessionId}
            entries={op.entries}
            op={op}
            layout={layout}
            onSelect={onSelect}
            onDirectory={setPath}
          >
            {query.isPending && (
              <div className="space-y-3 p-3" role="status" aria-label={t("common.loadingFiles")}>
                <Skeleton className="h-4 w-3/4" />
                <Skeleton className="h-4 w-1/2" />
              </div>
            )}
            {query.error && (
              <div role="alert" className="p-3 text-sm">
                <p className="text-destructive">
                  {t("canvas.couldNotLoadFiles")} {errorMessage(query.error)}
                </p>
                <Button
                  size="sm"
                  variant="outline"
                  className="mt-3"
                  onClick={() => void op.refresh()}
                >
                  {t("common.retry")}
                </Button>
              </div>
            )}
            {query.isSuccess && !op.draft && !query.entries.length && (
              <p className="p-3 text-sm text-muted-foreground">
                {location === "session"
                  ? query.hasMore
                    ? t("canvas.noFilesInThisBatchLoadMoreTo")
                    : t("files.noFilesInThisConversationYet")
                  : t("files.thisFolderIsEmptyFilesCreatedByMorph")}
              </p>
            )}
            {query.hasMore && (
              <div className="flex justify-center py-2">
                <Button
                  size="sm"
                  variant="ghost"
                  className="gap-1 font-normal text-muted-foreground disabled:bg-transparent"
                  aria-busy={query.isFetchingNextPage}
                  disabled={query.isFetchingNextPage}
                  onClick={() => void query.loadMore()}
                >
                  {t("files.loadMoreFiles")}
                  {query.isFetchingNextPage ? (
                    <LoaderCircle aria-hidden="true" className="motion-safe:animate-spin" />
                  ) : (
                    <ChevronDown aria-hidden="true" />
                  )}
                </Button>
              </div>
            )}
            {op.filter && !op.entries.length && !!query.entries.length && (
              <p className="p-4 text-xs text-muted-foreground">{t("manager.noTags")}</p>
            )}
          </FileList>
          <FileFooter op={op} />
        </>
      )}
    </aside>
  );
}
