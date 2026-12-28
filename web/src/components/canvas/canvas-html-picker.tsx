import * as Dialog from "@radix-ui/react-dialog";
import { Check, FileCode2, Upload } from "lucide-react";
import { useRef, useState } from "react";
import { Button } from "@/components/ui/button";
import { CloseButton } from "@/components/ui/close-button";
import { PanelHeader, PanelTitle } from "@/components/ui/panel-header";
import { Textarea } from "@/components/ui/textarea";
import { useFilePages } from "@/hooks/use-file-pages";
import { useMessages } from "@/i18n";
import { errorMessage } from "@/lib/api";
import { fileKey, isHtmlFile, type ManagedFile, PREVIEW_MAX_BYTES } from "@/lib/files";
import { formatBytes } from "@/lib/utils";
import { CanvasSheet } from "./canvas-sheet";

export function CanvasHtmlPicker({
  sessionId,
  existing,
  onAdd,
  onClose,
}: {
  sessionId: string;
  existing: Set<string>;
  onAdd: (file: ManagedFile | File) => Promise<void>;
  onClose: () => void;
}) {
  const t = useMessages();
  const picker = useRef<HTMLInputElement>(null);
  const [source, setSource] = useState("");
  const [pending, setPending] = useState(false);
  const [error, setError] = useState("");
  const query = useFilePages(sessionId, "session", "workspace", "", true);
  const pages = query.entries.filter(isHtmlFile);

  async function add(file: ManagedFile | File) {
    if (pending) return;
    if (file instanceof File) {
      if (!/\.html?$/i.test(file.name)) return setError(t("canvas.invalidHtml"));
      if (file.size > PREVIEW_MAX_BYTES) return setError(t("files.thisFileIsLargerThanThe8MB"));
    }
    setPending(true);
    setError("");
    try {
      await onAdd(file);
      onClose();
    } catch (failure) {
      setError(errorMessage(failure));
      setPending(false);
    }
  }

  return (
    <Dialog.Root open onOpenChange={(open) => !open && onClose()}>
      <Dialog.Portal>
        <Dialog.Overlay data-canvas-control className="fixed inset-0 z-[70] bg-black/25" />
        <Dialog.Content asChild onKeyDown={(e) => e.stopPropagation()}>
          <CanvasSheet className="fixed top-1/2 left-1/2 z-[75] max-h-[90dvh] w-[min(30rem,100vw-1.5rem)] -translate-x-1/2 -translate-y-1/2 overflow-hidden outline-none">
            <PanelHeader>
              <FileCode2 className="size-4 text-primary" />
              <Dialog.Title asChild>
                <PanelTitle className="flex-1">{t("canvas.htmlCard")}</PanelTitle>
              </Dialog.Title>
              <CloseButton aria-label={t("canvas.closeHtml")} onClick={onClose} />
            </PanelHeader>
            <div className="space-y-3 overflow-y-auto p-4 text-sm">
              <Dialog.Description className="text-xs text-muted-foreground">
                {t("canvas.htmlPickerHint")}
              </Dialog.Description>
              <div className="flex items-center justify-between gap-1">
                <h3 className="font-medium">{t("common.sessionFiles")}</h3>
                <input
                  ref={picker}
                  className="hidden"
                  type="file"
                  accept=".html,.htm,text/html"
                  aria-label={t("canvas.uploadHtml")}
                  onChange={(event) => {
                    const file = event.target.files?.[0];
                    event.target.value = "";
                    if (file) void add(file);
                  }}
                />
                <Button
                  size="sm"
                  variant="outline"
                  disabled={pending}
                  onClick={() => picker.current?.click()}
                >
                  <Upload /> {t("canvas.uploadHtml")}
                </Button>
              </div>
              <div className="max-h-48 space-y-1 overflow-y-auto">
                {pages.map((file) => (
                  <button
                    type="button"
                    key={fileKey(file)}
                    className="flex w-full items-center gap-2 rounded-lg bg-muted/60 p-2 text-left hover:bg-accent"
                    disabled={pending}
                    aria-label={t("canvas.addToCanvas", { 0: file.name })}
                    title={file.path}
                    onClick={() => void add(file)}
                  >
                    <FileCode2 className="size-4 shrink-0 text-primary" />
                    <span className="min-w-0 flex-1">
                      <span className="block truncate font-medium">{file.name}</span>
                      <span className="block truncate text-xs text-muted-foreground">
                        {file.path}
                      </span>
                    </span>
                    <span className="text-xs text-muted-foreground">
                      {formatBytes(file.size_bytes)}
                    </span>
                    {existing.has(fileKey(file)) && (
                      <Check className="size-4" aria-label={t("canvas.alreadyOnCanvas")} />
                    )}
                  </button>
                ))}
                {query.isPending && <p role="status">{t("canvas.loadingSessionFiles")}</p>}
                {query.error && (
                  <p role="alert">
                    {errorMessage(query.error)}{" "}
                    <Button size="xs" variant="outline" onClick={() => void query.refresh()}>
                      {t("common.retry")}
                    </Button>
                  </p>
                )}
                {query.isSuccess && !pages.length && (
                  <p className="text-xs text-muted-foreground">{t("canvas.noHtmlFiles")}</p>
                )}
                {query.hasMore && (
                  <Button
                    size="xs"
                    variant="secondary"
                    disabled={query.isFetchingNextPage}
                    onClick={() => void query.loadMore()}
                  >
                    {t("common.loadMore")}
                  </Button>
                )}
              </div>
              <label className="block space-y-2 border-t border-border pt-3 font-medium">
                <span>{t("canvas.pasteHtml")}</span>
                <Textarea
                  value={source}
                  disabled={pending}
                  onChange={(event) => setSource(event.target.value)}
                  placeholder="<!doctype html>…"
                  className="h-32 font-mono text-xs font-normal"
                  spellCheck={false}
                />
              </label>
              {error && (
                <p role="alert" className="break-words text-xs text-destructive">
                  {error}
                </p>
              )}
              <div className="flex justify-end">
                <Button
                  size="sm"
                  disabled={!source.trim() || pending}
                  onClick={() => void add(new File([source], "page.html", { type: "text/html" }))}
                >
                  {pending ? t("common.uploading") : t("common.addToCanvas")}
                </Button>
              </div>
            </div>
          </CanvasSheet>
        </Dialog.Content>
      </Dialog.Portal>
    </Dialog.Root>
  );
}
