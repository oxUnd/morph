import { ChevronRight, FileImage, FileText, Music2 } from "lucide-react";
import { createContext, type ReactNode, useContext, useEffect, useRef, useState } from "react";
import { Button } from "@/components/ui/button";
import { useFileImage } from "@/hooks/use-file-image";
import { useManagedFile } from "@/hooks/use-managed-file";
import { useMessages, valueLabel } from "@/i18n";
import { useFileManager } from "@/lib/file-context";
import { type FileReference, fileKey, isHeif, type MediaInfo } from "@/lib/files";
import { audioFormat } from "@/lib/media-info";
import { cn, formatBytes } from "@/lib/utils";
import { AudioFileCard } from "./audio-file-card";
import { AudioPlayer } from "./audio-player";
import { FileActions } from "./file-actions";
import { FileHoverPreview } from "./file-hover-preview";
import { FileMediaDetails } from "./file-media-details";
import { VideoBadge } from "./video-badge";

const FileLinkScope = createContext(false);

export function FileLink({
  reference,
  children,
  mention = false,
  className,
  onOpen,
}: {
  reference: FileReference;
  children: ReactNode;
  mention?: boolean;
  className?: string;
  onOpen?: () => void;
}) {
  const manager = useFileManager();
  const nested = useContext(FileLinkScope);
  if (nested) return <>{children}</>;
  return (
    <button
      type="button"
      className={cn(
        mention
          ? "inline-flex max-w-full items-baseline rounded border border-primary/20 bg-primary/5 px-1 text-left text-primary hover:bg-primary/10"
          : "inline break-all text-left text-primary underline underline-offset-4 hover:text-foreground",
        className,
      )}
      title={mention ? `${reference.root}/${reference.path}` : undefined}
      onClick={() => {
        manager?.open(reference);
        onOpen?.();
      }}
    >
      <FileLinkScope value={true}>
        {mention ? <span className="max-w-[18rem] truncate">{children}</span> : children}
      </FileLinkScope>
    </button>
  );
}

export function FileMedia({
  sessionId,
  reference,
  alt,
  generated = false,
}: {
  sessionId: string;
  reference: FileReference;
  alt: string;
  generated?: boolean;
}) {
  const t = useMessages();

  const [expanded, setExpanded] = useState(false);
  const [nearby, setNearby] = useState(false);
  const [measured, setMeasured] = useState<{ key: string; info: MediaInfo }>();
  const card = useRef<HTMLSpanElement>(null);
  const nested = useContext(FileLinkScope);
  const { metadata, content, objectUrl, streamUrl } = useManagedFile(sessionId, reference, {
    preview: !generated || expanded,
    collapseGenerated: !expanded,
    collapseImages: !expanded,
    collapseVideos: !expanded,
    thumbnail: nearby,
    inlineAudio: true,
  });
  const file = metadata.data;
  const mediaUrl = streamUrl || objectUrl;
  const visual = /^(image|video)\//.test(file?.mime ?? "");
  const video = !!file?.mime.startsWith("video/");
  const audio = !!file?.mime.startsWith("audio/");
  const cover = useFileImage(
    sessionId,
    file,
    nearby && !nested && (video || (!!file && isHeif(file))),
    "thumbnail",
  );
  const [failedCover, setFailedCover] = useState("");
  const thumbnail = cover.url || (!video ? objectUrl : "");
  const collapsible = generated || !!file?.generation || visual || audio;
  const identity = file ? `${fileKey(file)}:${file.version ?? file.modified_at}` : "";
  function remember(width: number, height: number, duration?: number) {
    if (file && isHeif(file)) return;
    if (width > 0 && height > 0)
      setMeasured({ key: identity, info: { width, height, duration_seconds: duration } });
  }
  useEffect(() => {
    if (!collapsible || !card.current || typeof IntersectionObserver === "undefined") return;
    const observer = new IntersectionObserver(
      (entries) => {
        setNearby(entries.some((entry) => entry.isIntersecting));
      },
      { rootMargin: "160px" },
    );
    observer.observe(card.current);
    return () => observer.disconnect();
  }, [collapsible]);
  const unavailable = metadata.isError || content.isError;
  const title =
    alt && !/^Generated (image|video|audio|file)$/i.test(alt)
      ? alt
      : file?.name || alt || t("chat.generatedFile");
  if (file && audio && streamUrl && !nested)
    return (
      <AudioFileCard
        key={identity}
        sessionId={sessionId}
        file={file}
        url={streamUrl}
        title={title}
        nearby={nearby}
        cardRef={card}
      />
    );
  const media =
    file?.mime.startsWith("image/") && mediaUrl ? (
      <FileLink reference={file} className="block max-w-full">
        <img
          alt={alt}
          src={mediaUrl}
          className="my-3 max-h-[460px] max-w-full object-contain"
          onLoad={(event) =>
            remember(event.currentTarget.naturalWidth, event.currentTarget.naturalHeight)
          }
        />
      </FileLink>
    ) : file?.mime.startsWith("video/") && mediaUrl ? (
      // biome-ignore lint/a11y/useMediaCaption: generated media does not ship captions
      <video
        aria-label={file.name}
        src={mediaUrl}
        controls
        playsInline
        preload="metadata"
        className="my-3 max-h-[460px] max-w-full"
        onLoadedMetadata={(event) => {
          const player = event.currentTarget;
          remember(player.videoWidth, player.videoHeight, player.duration);
        }}
      />
    ) : file?.mime.startsWith("audio/") && mediaUrl ? (
      <AudioPlayer
        key={identity}
        name={file.name}
        url={mediaUrl}
        onInfo={(info) => setMeasured({ key: identity, info })}
      />
    ) : (
      <span className="my-2 inline-flex min-w-0 max-w-full flex-wrap items-center gap-2 text-sm">
        <FileText className="size-4 shrink-0 text-muted-foreground" />
        <FileLink reference={reference}>
          {alt || file?.name || reference.path || t("common.openFile")}
        </FileLink>
        <span className="text-xs text-muted-foreground">
          {unavailable
            ? t("files.fileUnavailable")
            : metadata.isPending || content.isFetching
              ? t("common.loading")
              : t("common.previewFile")}
        </span>
      </span>
    );
  if (collapsible) {
    if (nested) return <span>{file?.name || alt || t("chat.generatedFile")}</span>;
    return (
      <span
        ref={card}
        data-media-card={audio ? "audio" : video ? "video" : visual ? "image" : "file"}
        className="@container/file my-3 block w-full min-w-0 max-w-full rounded-xl border border-border bg-card"
      >
        <span className="flex items-center gap-3 px-4 pt-3">
          <FileHoverPreview sessionId={sessionId} reference={file ?? reference} resolved={file}>
            {video ? (
              <button
                type="button"
                aria-label={`${file?.name || title} ${expanded ? t("common.collapse") : t("common.expand")} ${valueLabel("video")}`}
                aria-expanded={expanded}
                onClick={() => setExpanded(!expanded)}
                className="group/poster relative size-14 shrink-0 overflow-hidden rounded-lg bg-muted"
              >
                {thumbnail && thumbnail !== failedCover && (
                  <img
                    src={thumbnail}
                    alt=""
                    className="size-full object-cover"
                    onError={() => setFailedCover(thumbnail)}
                  />
                )}
                <VideoBadge />
              </button>
            ) : (
              <span className="flex size-14 shrink-0 items-center justify-center overflow-hidden rounded-lg bg-muted text-muted-foreground">
                {file?.mime.startsWith("image/") && thumbnail && thumbnail !== failedCover ? (
                  <img
                    src={thumbnail}
                    onError={() => setFailedCover(thumbnail)}
                    alt=""
                    className="size-full object-cover"
                    onLoad={(event) =>
                      remember(event.currentTarget.naturalWidth, event.currentTarget.naturalHeight)
                    }
                  />
                ) : audio ? (
                  <Music2 className="size-5" />
                ) : visual ? (
                  <FileImage className="size-5" />
                ) : (
                  <FileText className="size-5" />
                )}
              </span>
            )}
          </FileHoverPreview>
          <span className="min-w-0 flex-1">
            <span className="block truncate text-sm font-medium" title={title}>
              {title}
            </span>
            {file && (
              <span className="mt-1 block text-xs text-muted-foreground">
                {audio ? audioFormat(file.mime) : file.mime.split("/")[1]?.toUpperCase()} ·{" "}
                {formatBytes(file.size_bytes)}
              </span>
            )}
            {file && title !== file.name && (
              <span
                className="mt-0.5 block truncate text-caption text-muted-foreground"
                title={file.name}
              >
                {file.name}
              </span>
            )}
            {file && (visual || audio) && (
              <FileMediaDetails
                sessionId={sessionId}
                file={file}
                enabled={nearby || expanded}
                measured={measured?.key === identity ? measured.info : undefined}
              />
            )}
          </span>
        </span>
        <span className="flex flex-wrap items-center gap-2 px-4 pb-3 pt-2">
          {audio && streamUrl ? (
            <FileLink reference={file ?? reference} className="px-1 text-xs">
              {t("common.openFile")}
            </FileLink>
          ) : (
            <Button
              variant="outline"
              size="sm"
              type="button"
              aria-expanded={expanded}
              aria-label={`${file?.name || alt || t("chat.generatedFile")} ${expanded ? t("common.hide") : t("common.previewLabel")}`}
              className="gap-1 px-2"
              onClick={() => setExpanded(!expanded)}
            >
              <ChevronRight
                className={cn("size-3.5 shrink-0 text-muted-foreground", expanded && "rotate-90")}
              />
              <span>{expanded ? t("common.hide") : t("common.previewLabel")}</span>
            </Button>
          )}
          {file && <FileActions file={file} generated={generated} />}
        </span>
        {(expanded || (audio && streamUrl)) && (
          <span
            className={
              audio
                ? "block min-w-0 border-t border-border p-3"
                : "block min-w-0 border-t border-border px-3"
            }
          >
            {media}
          </span>
        )}
      </span>
    );
  }
  return (
    <span className="@container/file relative block min-w-0 max-w-full">
      {file && !nested && (
        <span className="absolute right-1 top-1 z-10 rounded bg-background/95">
          <FileActions file={file} />
        </span>
      )}
      {media}
    </span>
  );
}
