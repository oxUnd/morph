import { Download } from "lucide-react";
import { useEffect, useRef, useState } from "react";
import { Markdown } from "@/components/markdown";
import { Button } from "@/components/ui/button";
import { CodeBlock } from "@/components/ui/code-block";
import { Skeleton } from "@/components/ui/skeleton";
import { useManagedFile } from "@/hooks/use-managed-file";
import { useMessages } from "@/i18n";
import { api, errorMessage } from "@/lib/api";
import { fileCodeLanguage } from "@/lib/code-language";
import { FileBaseContext, useFileManager } from "@/lib/file-context";
import {
  type CanvasFileSource,
  type FileReference,
  fileKey,
  isHeif,
  type ManagedFile,
  type MediaInfo,
  PREVIEW_MAX_BYTES,
} from "@/lib/files";
import { prepareHtmlPreview } from "@/lib/html-preview";
import { formatBytes } from "@/lib/utils";
import { FileAction } from "./file-action";
import { FileActions } from "./file-actions";
import { FileMediaDetails } from "./file-media-details";
import { MediaPreview } from "./media-preview";

function HtmlPreview({
  sessionId,
  reference,
  html,
}: {
  sessionId: string;
  reference: FileReference;
  html: string;
}) {
  const t = useMessages();

  const manager = useFileManager();
  const frame = useRef<HTMLIFrameElement>(null);
  const [page, setPage] = useState("");
  const [error, setError] = useState("");
  const identity = fileKey(reference);
  // biome-ignore lint/correctness/useExhaustiveDependencies: stable file identity determines preparation
  useEffect(() => {
    let disposed = false;
    const urls: string[] = [];
    setPage("");
    setError("");
    prepareHtmlPreview(
      html,
      reference,
      (file) => api.fileContent(sessionId, file, true),
      (blob) => {
        const url = URL.createObjectURL(blob);
        if (disposed) URL.revokeObjectURL(url);
        else urls.push(url);
        return url;
      },
    )
      .then((value) => {
        if (!disposed) setPage(value);
      })
      .catch((failure) => {
        if (!disposed) setError(errorMessage(failure));
      });
    return () => {
      disposed = true;
      urls.forEach((url) => {
        URL.revokeObjectURL(url);
      });
    };
  }, [sessionId, identity, html]);
  useEffect(() => {
    const receive = (event: MessageEvent) => {
      if (event.source !== frame.current?.contentWindow || event.data?.type !== "morph.open-file")
        return;
      const value = event.data.file;
      if (
        value &&
        typeof value.path === "string" &&
        (value.root === undefined || value.root === "workspace" || value.root === "output")
      )
        manager?.open({ root: value.root, path: value.path });
    };
    window.addEventListener("message", receive);
    return () => window.removeEventListener("message", receive);
  }, [manager]);
  if (error)
    return (
      <p role="alert" className="p-5 text-sm text-destructive">
        {t("files.couldNotPreparePreview")} {error}
        {t("files.useSourceOrDownloadTheFile")}
      </p>
    );
  if (!page) return <Skeleton className="m-5 h-40" />;
  return (
    <iframe
      ref={frame}
      title={t("files.htmlFilePreview")}
      sandbox="allow-scripts"
      srcDoc={page}
      className="absolute inset-0 block h-full min-h-0 w-full min-w-0 border-0 bg-white"
    />
  );
}

export function FilePreview({
  sessionId,
  reference,
  onLocation,
  canvasFile,
}: {
  sessionId: string;
  reference: FileReference;
  onLocation: (file: ManagedFile) => void;
  canvasFile?: CanvasFileSource;
}) {
  const t = useMessages();

  const { metadata, content, objectUrl, streamUrl } = useManagedFile(sessionId, reference, {
    canvasFile,
  });
  const [text, setText] = useState<string | null>(null);
  const [textError, setTextError] = useState("");
  const [source, setSource] = useState(false);
  const [downloadError, setDownloadError] = useState("");
  const [downloading, setDownloading] = useState(false);
  const [failedMediaUrl, setFailedMediaUrl] = useState("");
  const [previewAttempt, setPreviewAttempt] = useState(0);
  const [measured, setMeasured] = useState<{ identity: string; info: MediaInfo }>();
  const file = metadata.data;
  const mediaUrl = streamUrl || objectUrl;
  const identity = file
    ? `${canvasFile?.itemId ?? "owned"}:${fileKey(file)}:${file.version ?? file.modified_at}`
    : "";
  const mediaError = !!mediaUrl && failedMediaUrl === mediaUrl;
  useEffect(() => {
    if (file) onLocation(file);
  }, [file, onLocation]);
  const html = file?.mime.startsWith("text/html");
  const markdown = file?.mime.startsWith("text/markdown");
  const language = file && fileCodeLanguage(file.name, file.mime);
  const isText =
    file &&
    !/^(image|video|audio)\//.test(file.mime) &&
    (language ||
      file.mime.startsWith("text/") ||
      file.mime === "application/json" ||
      /\.(?:toml|ya?ml|xml|csv|log|c|h|cpp|py|tsx?|jsx?|sh|org)$/i.test(file.name));
  // biome-ignore lint/correctness/useExhaustiveDependencies: explicit retry must reread a failed Blob even when its identity is unchanged
  useEffect(() => {
    let active = true;
    setText(null);
    setTextError("");
    if (isText && content.data)
      content.data
        .text()
        .then((value) => {
          if (active) setText(value);
        })
        .catch((error) => {
          if (active) setTextError(errorMessage(error));
        });
    return () => {
      active = false;
    };
  }, [content.data, isText, previewAttempt]);
  function retryPreview() {
    setFailedMediaUrl("");
    setPreviewAttempt((attempt) => attempt + 1);
    if (!streamUrl) void content.refetch();
  }
  async function download() {
    setDownloading(true);
    setDownloadError("");
    try {
      if (file?.stream_url) {
        const anchor = document.createElement("a");
        anchor.href = api.fileStreamUrl(file.stream_url, file.version);
        anchor.download = file.name;
        anchor.click();
        return;
      }
      const original = file && isHeif(file) ? undefined : content.data;
      const blob =
        original ??
        (canvasFile
          ? await api.canvasFile(sessionId, canvasFile.itemId)
          : await api.fileContent(sessionId, reference));
      const url = URL.createObjectURL(blob);
      const anchor = document.createElement("a");
      anchor.href = url;
      anchor.download = file?.name || "file";
      anchor.click();
      setTimeout(() => URL.revokeObjectURL(url), 1000);
    } catch (error) {
      setDownloadError(errorMessage(error));
    } finally {
      setDownloading(false);
    }
  }
  if (metadata.isPending)
    return (
      <div
        className="min-h-0 min-w-0 flex-1 space-y-3 overflow-auto p-5"
        role="status"
        aria-label={t("common.loadingFile")}
      >
        <Skeleton className="h-5 w-40" />
        <Skeleton className="h-40" />
      </div>
    );
  if (metadata.isError)
    return (
      <div className="min-h-0 min-w-0 flex-1 overflow-auto break-words p-5 text-sm" role="alert">
        <p className="text-destructive">
          {t("files.couldNotOpenFile")} {errorMessage(metadata.error)}
        </p>
        <p className="mt-2 text-muted-foreground">{t("files.itMayHaveBeenMovedRemovedOrBe")}</p>
        <Button
          variant="outline"
          size="sm"
          className="mt-4"
          onClick={() => void metadata.refetch()}
        >
          {t("common.retry")}
        </Button>
      </div>
    );
  if (!file) return null;
  return (
    <div className="@container/file flex min-h-0 min-w-0 flex-1 flex-col">
      <div className="flex min-w-0 shrink-0 flex-wrap items-center gap-x-3 gap-y-1 border-b border-border px-3 py-1.5 text-xs text-muted-foreground">
        {/^(image|video|audio)\//.test(file.mime) ? (
          <FileMediaDetails
            sessionId={sessionId}
            file={file}
            enabled={!canvasFile}
            canvasItemId={canvasFile?.itemId}
            measured={measured?.identity === identity ? measured.info : undefined}
            viewer
          />
        ) : (
          <span className="mr-auto text-xs text-muted-foreground">
            {formatBytes(file.size_bytes)}
          </span>
        )}
        <fieldset
          aria-label={t("common.fileActions")}
          className="ml-auto flex shrink-0 items-center gap-1"
        >
          {(html || markdown) && !canvasFile && (
            <fieldset className="flex gap-1" aria-label={t("common.fileView")}>
              <Button
                size="sm"
                variant={source ? "ghost" : "secondary"}
                aria-pressed={!source}
                onClick={() => setSource(false)}
              >
                {t("common.previewLabel")}
              </Button>
              <Button
                size="sm"
                variant={source ? "secondary" : "ghost"}
                aria-pressed={source}
                onClick={() => setSource(true)}
              >
                {t("common.source")}
              </Button>
            </fieldset>
          )}
          {!canvasFile && <FileActions file={file} viewer />}
          <FileAction
            viewer
            icon={Download}
            label={downloading ? t("common.downloading") : t("common.download")}
            disabled={downloading}
            onClick={() => void download()}
          />
        </fieldset>
      </div>
      {downloadError && (
        <p role="alert" className="shrink-0 break-words px-4 py-2 text-xs text-destructive">
          {t("files.downloadFailed")} {downloadError}
        </p>
      )}
      <div className="relative min-h-0 min-w-0 flex-1 overflow-hidden">
        {mediaError ? (
          <div role="alert" className="h-full overflow-auto break-words p-5 text-sm">
            <p className="text-destructive">
              {isHeif(file)
                ? t("files.couldNotDecodeThisHEICHEIFImageIn")
                : t("files.thisBrowserCouldNotPreviewTheFileCheck")}
            </p>
            <Button variant="outline" size="sm" className="mt-4" onClick={retryPreview}>
              {t("common.retryPreview")}
            </Button>
          </div>
        ) : (content.isError && !streamUrl) || textError ? (
          <div role="alert" className="h-full overflow-auto break-words p-5 text-sm">
            <p className="text-destructive">
              {t("files.couldNotLoadFile")} {textError || errorMessage(content.error)}
            </p>
            <Button variant="outline" size="sm" className="mt-4" onClick={retryPreview}>
              {t("common.retryPreview")}
            </Button>
          </div>
        ) : !streamUrl && (canvasFile || !isHeif(file)) && file.size_bytes > PREVIEW_MAX_BYTES ? (
          <p className="h-full overflow-auto p-5 text-sm text-muted-foreground">
            {t("files.thisFileIsLargerThanThe8MB")}
          </p>
        ) : (!streamUrl && content.isPending) || (isText && text === null) ? (
          <Skeleton className="m-5 h-40" role="status" aria-label={t("files.loadingPreview")} />
        ) : html && !source && !canvasFile ? (
          <HtmlPreview sessionId={sessionId} reference={file} html={text ?? ""} />
        ) : markdown && !source && !canvasFile ? (
          <section
            className="h-full min-h-0 min-w-0 overflow-auto"
            aria-label={t("files.contents", { 0: file.name })}
            // biome-ignore lint/a11y/noNoninteractiveTabindex: the document viewport needs keyboard scrolling
            tabIndex={0}
          >
            <FileBaseContext value={file}>
              <Markdown content={text ?? ""} className="p-5" document />
            </FileBaseContext>
          </section>
        ) : isText ? (
          <CodeBlock
            label={file.name}
            language={language}
            value={text ?? ""}
            variant="document"
            fill
          />
        ) : (/^(image|video|audio)\//.test(file.mime) || isHeif(file)) && mediaUrl ? (
          <MediaPreview
            key={`${identity}:${previewAttempt}`}
            interactive
            name={file.name}
            mime={isHeif(file) && !canvasFile ? "image/jpeg" : file.mime}
            url={mediaUrl}
            onError={() => setFailedMediaUrl(mediaUrl)}
            onInfo={(info) => {
              if (
                !isHeif(file) &&
                (((info.width ?? 0) > 0 && (info.height ?? 0) > 0) ||
                  (info.duration_seconds ?? 0) > 0)
              )
                setMeasured({ identity, info });
            }}
          />
        ) : (
          <p className="h-full overflow-auto p-5 text-sm text-muted-foreground">
            {t("files.downloadThisFileToOpenItLocally")}
          </p>
        )}
      </div>
    </div>
  );
}
