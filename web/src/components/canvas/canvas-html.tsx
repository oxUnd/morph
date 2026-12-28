import * as Dialog from "@radix-ui/react-dialog";
import { FileCode2, Maximize2, Play, RefreshCw, Square } from "lucide-react";
import { useEffect, useState } from "react";
import { Button } from "@/components/ui/button";
import { CloseButton } from "@/components/ui/close-button";
import { PanelHeader, PanelTitle } from "@/components/ui/panel-header";
import { Skeleton } from "@/components/ui/skeleton";
import { useMessages } from "@/i18n";
import { api, errorMessage } from "@/lib/api";
import { isHtmlFile, type ManagedFile, PREVIEW_MAX_BYTES } from "@/lib/files";
import { prepareHtmlPreview } from "@/lib/html-preview";
import { cn } from "@/lib/utils";
import { CanvasSheet } from "./canvas-sheet";

function HtmlFrame({ page, title, active }: { page: string; title: string; active: boolean }) {
  return (
    <iframe
      // Changing sandbox permissions requires a fresh browsing context.
      key={active ? "active" : "poster"}
      title={title}
      sandbox={active ? "allow-scripts" : ""}
      referrerPolicy="no-referrer"
      srcDoc={page}
      tabIndex={active ? 0 : -1}
      aria-hidden={!active}
      className={cn("block size-full min-h-0 border-0 bg-white", !active && "pointer-events-none")}
    />
  );
}

export function CanvasHtml({
  sessionId,
  file,
  onOpen,
}: {
  sessionId: string;
  file: ManagedFile;
  onOpen: () => void;
}) {
  const t = useMessages();
  const [page, setPage] = useState("");
  const [error, setError] = useState("");
  const [active, setActive] = useState(false);
  const [expanded, setExpanded] = useState(false);
  const [attempt, setAttempt] = useState(0);
  const { root, path, artifact } = file;
  const title = t("canvas.htmlPreview", { 0: file.name });
  const action = active ? t("canvas.stopHtml") : t("canvas.startHtml");
  // biome-ignore lint/correctness/useExhaustiveDependencies: refresh also reloads dependencies when the HTML is unchanged.
  useEffect(() => {
    const controller = new AbortController();
    const { signal } = controller;
    const reference = { root, path, artifact };
    async function prepare() {
      const meta = await api.fileMeta(sessionId, reference, signal);
      if (meta.type !== "file" || !isHtmlFile(meta)) throw new Error(t("canvas.invalidHtml"));
      if (meta.size_bytes > PREVIEW_MAX_BYTES)
        throw new Error(t("files.thisFileIsLargerThanThe8MB"));
      const source = await api.fileContent(sessionId, meta, true, signal);
      const html = await source.text();
      signal.throwIfAborted();
      return prepareHtmlPreview(
        html,
        meta,
        (asset) => api.fileContent(sessionId, asset, true, signal),
        "canvas",
      );
    }
    setPage("");
    setError("");
    prepare().then(
      (value) => {
        if (!signal.aborted) setPage(value);
      },
      (failure) => {
        if (!signal.aborted) setError(errorMessage(failure));
      },
    );
    return () => controller.abort();
  }, [sessionId, root, path, artifact, attempt, t]);

  return (
    <Dialog.Root open={expanded} onOpenChange={setExpanded}>
      <div className="relative min-h-0 flex-1 overflow-hidden bg-muted">
        {error ? (
          <p role="alert" className="h-full overflow-auto break-words p-3 text-xs text-destructive">
            {t("files.couldNotPreparePreview")} {error}
          </p>
        ) : page ? (
          <>
            <HtmlFrame page={page} title={title} active={active && !expanded} />
            {!active && (
              <button
                type="button"
                data-canvas-pan
                aria-label={t("canvas.interactWithHtml", { 0: file.name })}
                title={t("canvas.startHtml")}
                className="absolute inset-0 cursor-pointer focus-visible:-outline-offset-2"
                onClick={() => setActive(true)}
              />
            )}
          </>
        ) : (
          <Skeleton className="size-full" role="status" aria-label={t("files.loadingPreview")} />
        )}
      </div>
      <div
        data-canvas-control
        className="@container/html flex shrink-0 items-center gap-0.5 overflow-x-auto rounded-b border-t border-border px-1.5 py-1 text-muted-foreground"
      >
        <Button
          size="xs"
          variant={active ? "secondary" : "ghost"}
          aria-label={action}
          title={action}
          disabled={!page}
          onClick={() => setActive(!active)}
          className="text-primary"
        >
          {active ? <Square /> : <Play />}
          <span className="hidden @min-[15rem]/html:inline">{action}</span>
        </Button>
        <span className="ml-auto font-mono text-caption">HTML</span>
        <Button
          size="icon-xs"
          variant="ghost"
          aria-label={t("common.refresh")}
          title={t("common.refresh")}
          onClick={() => {
            setActive(false);
            setAttempt((value) => value + 1);
          }}
        >
          <RefreshCw />
        </Button>
        <Button
          size="icon-xs"
          variant="ghost"
          aria-label={t("common.openFile")}
          title={t("common.openFile")}
          onClick={onOpen}
        >
          <FileCode2 />
        </Button>
        <Dialog.Trigger asChild>
          <Button
            size="icon-xs"
            variant="ghost"
            disabled={!page}
            aria-label={t("common.expandWithValue", { 0: file.name })}
            title={t("common.expand")}
          >
            <Maximize2 />
          </Button>
        </Dialog.Trigger>
      </div>
      <Dialog.Portal>
        <Dialog.Overlay data-canvas-control className="fixed inset-0 z-[70] bg-black/30" />
        <Dialog.Content asChild aria-describedby={undefined} onKeyDown={(e) => e.stopPropagation()}>
          <CanvasSheet className="fixed inset-3 z-[75] overflow-hidden outline-none">
            <PanelHeader>
              <FileCode2 className="size-4 shrink-0 text-primary" />
              <Dialog.Title asChild>
                <PanelTitle className="flex-1">{file.name}</PanelTitle>
              </Dialog.Title>
              <Dialog.Close asChild>
                <CloseButton aria-label={t("canvas.closeHtml")} />
              </Dialog.Close>
            </PanelHeader>
            <HtmlFrame page={page} title={title} active />
          </CanvasSheet>
        </Dialog.Content>
      </Dialog.Portal>
    </Dialog.Root>
  );
}
