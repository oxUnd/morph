import { Download } from "lucide-react";
import { useEffect, useRef, useState } from "react";
import { Markdown } from "@/components/markdown";
import { Button } from "@/components/ui/button";
import { CodeBlock } from "@/components/ui/code-block";
import { Skeleton } from "@/components/ui/skeleton";
import { useManagedFile } from "@/hooks/use-managed-file";
import { api, errorMessage } from "@/lib/api";
import { FileBaseContext, useFileManager } from "@/lib/file-context";
import { type FileReference, fileKey, type ManagedFile, PREVIEW_MAX_BYTES } from "@/lib/files";
import { prepareHtmlPreview } from "@/lib/html-preview";
import { formatBytes } from "@/lib/utils";
import { FileActions } from "./file-actions";

function HtmlPreview({
  sessionId,
  reference,
  html,
}: {
  sessionId: string;
  reference: FileReference;
  html: string;
}) {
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
        Could not prepare preview: {error}. Use Source or download the file.
      </p>
    );
  if (!page) return <Skeleton className="m-5 h-40" />;
  return (
    <iframe
      ref={frame}
      title="HTML file preview"
      sandbox="allow-scripts"
      srcDoc={page}
      className="h-full min-h-[420px] w-full border-0 bg-white"
    />
  );
}

export function FilePreview({
  sessionId,
  reference,
  onLocation,
}: {
  sessionId: string;
  reference: FileReference;
  onLocation: (file: ManagedFile) => void;
}) {
  const { metadata, content, objectUrl, streamUrl } = useManagedFile(sessionId, reference);
  const [text, setText] = useState("");
  const [source, setSource] = useState(false);
  const [downloadError, setDownloadError] = useState("");
  const [downloading, setDownloading] = useState(false);
  const [failedMediaUrl, setFailedMediaUrl] = useState("");
  const file = metadata.data;
  const mediaUrl = streamUrl || objectUrl;
  const mediaError = !!mediaUrl && failedMediaUrl === mediaUrl;
  useEffect(() => {
    if (file) onLocation(file);
  }, [file, onLocation]);
  const html = file?.mime.startsWith("text/html");
  const markdown = file?.mime.startsWith("text/markdown");
  const isText =
    file &&
    (file.mime.startsWith("text/") ||
      file.mime === "application/json" ||
      /\.(?:toml|ya?ml|xml|csv|log|c|h|cpp|py|tsx?|jsx?|sh|org)$/i.test(file.name));
  useEffect(() => {
    let active = true;
    setText("");
    if (isText && content.data)
      content.data.text().then((value) => {
        if (active) setText(value);
      });
    return () => {
      active = false;
    };
  }, [content.data, isText]);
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
      const blob = content.data ?? (await api.fileContent(sessionId, reference));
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
      <div className="space-y-3 p-5" role="status" aria-label="Loading file">
        <Skeleton className="h-5 w-40" />
        <Skeleton className="h-40" />
      </div>
    );
  if (metadata.isError)
    return (
      <div className="p-5 text-sm" role="alert">
        <p className="text-destructive">Could not open file: {errorMessage(metadata.error)}</p>
        <p className="mt-2 text-muted-foreground">
          It may have been moved, removed, or be outside your workspace.
        </p>
        <Button
          variant="outline"
          size="sm"
          className="mt-4"
          onClick={() => void metadata.refetch()}
        >
          Retry
        </Button>
      </div>
    );
  if (!file) return null;
  return (
    <div className="flex min-h-0 flex-1 flex-col">
      <div className="flex flex-wrap items-center gap-2 border-b border-border px-4 py-2">
        <span className="mr-auto text-xs text-muted-foreground">
          {formatBytes(file.size_bytes)}
        </span>
        {(html || markdown) && (
          <fieldset className="flex gap-1" aria-label="File view">
            <Button
              size="sm"
              variant={source ? "ghost" : "secondary"}
              aria-pressed={!source}
              onClick={() => setSource(false)}
            >
              Preview
            </Button>
            <Button
              size="sm"
              variant={source ? "secondary" : "ghost"}
              aria-pressed={source}
              onClick={() => setSource(true)}
            >
              Source
            </Button>
          </fieldset>
        )}
        <FileActions file={file} />
        <Button size="sm" variant="ghost" disabled={downloading} onClick={() => void download()}>
          <Download />
          {downloading ? "Downloading…" : "Download"}
        </Button>
      </div>
      {downloadError && (
        <p role="alert" className="px-4 py-2 text-xs text-destructive">
          Download failed: {downloadError}
        </p>
      )}
      <div className="min-h-0 flex-1 overflow-auto">
        {mediaError ? (
          <p role="alert" className="p-5 text-sm text-destructive">
            This browser could not preview the file. Download it to open with a compatible app.
          </p>
        ) : content.isError && !streamUrl ? (
          <p role="alert" className="p-5 text-sm text-destructive">
            Could not load file: {errorMessage(content.error)}
          </p>
        ) : !streamUrl && file.size_bytes > PREVIEW_MAX_BYTES ? (
          <p className="p-5 text-sm text-muted-foreground">
            This file is larger than the 8 MB preview limit. Download it to open locally.
          </p>
        ) : content.isPending && !streamUrl ? (
          <Skeleton className="m-5 h-40" />
        ) : html && !source ? (
          <HtmlPreview sessionId={sessionId} reference={file} html={text} />
        ) : markdown && !source ? (
          <FileBaseContext value={file}>
            <Markdown content={text} className="p-5" />
          </FileBaseContext>
        ) : isText ? (
          <div className="p-4">
            <CodeBlock label={file.name} value={text} />
          </div>
        ) : file.mime.startsWith("image/") && mediaUrl ? (
          <img
            className="mx-auto h-auto max-w-full p-4"
            src={mediaUrl}
            alt={file.name}
            onError={() => setFailedMediaUrl(mediaUrl)}
          />
        ) : file.mime.startsWith("video/") && mediaUrl ? (
          // biome-ignore lint/a11y/useMediaCaption: generated video does not ship captions
          <video
            src={mediaUrl}
            controls
            playsInline
            preload="metadata"
            className="w-full"
            onError={() => setFailedMediaUrl(mediaUrl)}
          />
        ) : file.mime.startsWith("audio/") && mediaUrl ? (
          // biome-ignore lint/a11y/useMediaCaption: generated audio does not ship captions
          <audio
            src={mediaUrl}
            controls
            preload="metadata"
            className="m-4 max-w-full"
            onError={() => setFailedMediaUrl(mediaUrl)}
          />
        ) : (
          <p className="p-5 text-sm text-muted-foreground">
            Download this file to open it locally.
          </p>
        )}
      </div>
    </div>
  );
}
