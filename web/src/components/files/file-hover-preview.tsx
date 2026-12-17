import { Maximize, Pause, Play, X } from "lucide-react";
import { type CSSProperties, type ReactNode, useRef, useState } from "react";
import {
  HoverPreview,
  type HoverPreviewProps,
  type PreviewDisplay,
} from "@/components/ui/hover-preview";
import { Input } from "@/components/ui/input";
import { useFileImage } from "@/hooks/use-file-image";
import { useFileMediaInfo } from "@/hooks/use-file-media-info";
import { useMessages } from "@/i18n";
import { api } from "@/lib/api";
import { type FileReference, fileKey, isHeif, type ManagedFile } from "@/lib/files";
import { mediaClock } from "@/lib/media-info";
import { cn, formatBytes } from "@/lib/utils";
import { FileThumbnail, useThumbnailMeta } from "./file-thumbnail";

// A restored message has a path, not a listing entry. Only request thumbnails
// for media paths, and check the authorized metadata before rendering a player.
export function isVisualFile(file: ManagedFile | FileReference) {
  if ("mime" in file)
    return file.type === "file" && (/^(image|video)\//.test(file.mime) || isHeif(file));
  return /\.(?:png|jpe?g|gif|webp|avif|bmp|svg|heic|heif|mp4|webm|mov|m4v|ogv|mkv)$/i.test(
    file.path,
  );
}

export function InlineFile({
  sessionId,
  reference,
  children,
  draft = false,
}: {
  sessionId?: string;
  reference: FileReference;
  children: ReactNode;
  draft?: boolean;
}) {
  if (!sessionId || !isVisualFile(reference)) return <>{children}</>;
  return (
    <FileHoverPreview
      sessionId={sessionId}
      reference={reference}
      draft={draft}
      className="min-w-0 max-w-full shrink items-center gap-1 align-middle text-sm"
    >
      <FileThumbnail
        sessionId={sessionId}
        file={reference}
        showVideoBadge={false}
        className="size-[1.2rem] rounded-[3px] [&_img]:object-cover [&_svg]:size-3.5"
      />
      <span className="min-w-0 max-w-[18rem] truncate">{children}</span>
    </FileHoverPreview>
  );
}

interface PreviewProps {
  sessionId: string;
  reference: FileReference | ManagedFile;
  resolved?: ManagedFile;
}

export function FileHoverPreview({
  sessionId,
  reference,
  resolved,
  children,
  ...trigger
}: PreviewProps & HoverPreviewProps) {
  const t = useMessages();
  if (!isVisualFile(reference)) return <>{children}</>;
  return (
    <HoverPreview
      {...trigger}
      label={t("common.filePreview")}
      preview={(display) => (
        <PreviewContent
          sessionId={sessionId}
          reference={reference}
          resolved={resolved}
          key={sessionId + fileKey(reference)}
          {...display}
        />
      )}
    >
      {children}
    </HoverPreview>
  );
}

function PreviewContent({
  sessionId,
  reference,
  resolved,
  ...display
}: PreviewProps & PreviewDisplay) {
  const t = useMessages();
  const metadata = useThumbnailMeta(sessionId, reference, !resolved);
  const file = resolved ?? metadata.data;
  if (!file || !isVisualFile(file))
    return (
      <span role="status" className="block p-3 text-xs text-muted-foreground">
        {metadata.isPending ? t("common.loadingFile") : t("files.fileUnavailable")}
      </span>
    );
  return (
    <PreviewMedia
      key={file.version ?? file.modified_at}
      sessionId={sessionId}
      file={file}
      {...display}
    />
  );
}

function PreviewMedia({
  sessionId,
  file,
  expanded,
  enlarge,
}: { sessionId: string; file: ManagedFile } & PreviewDisplay) {
  const t = useMessages();
  const player = useRef<HTMLVideoElement>(null);
  const [failed, setFailed] = useState(false);
  const [playing, setPlaying] = useState(false);
  const [nativeControls, setNativeControls] = useState(false);
  const [time, setTime] = useState(0);
  const [duration, setDuration] = useState(0);
  const [size, setSize] = useState<{ width: number; height: number }>();
  const video = file.mime.startsWith("video/");
  const heif = isHeif(file);
  const info = useFileMediaInfo(sessionId, file, true).data;
  const cover = useFileImage(sessionId, file, video || heif, heif ? "preview" : "thumbnail");
  const url = heif
    ? cover.url
    : file.stream_url && api.fileStreamUrl(file.stream_url, file.version);
  const width = info?.width ?? size?.width;
  const height = info?.height ?? size?.height;
  const aspect = width && height ? width / height : 1;
  const length = duration || info?.duration_seconds || 0;
  const format = file.name.match(/\.([a-z0-9]{1,10})$/i)?.[1] ?? file.mime.split("/")[1];
  const unavailable = failed || (!url && (!heif || !cover.isPending));
  function toggle() {
    const media = player.current;
    if (!media) return;
    if (!media.paused) media.pause();
    else
      void media.play().catch((error) => {
        // If playback needs a direct browser gesture, leave the poster and
        // native play button available. Media errors arrive via onError.
        if (error.name !== "AbortError") setNativeControls(true);
      });
  }
  return (
    <div
      className={cn("relative", expanded && "w-[min(90vw,72rem)]")}
      style={
        expanded
          ? undefined
          : {
              width: `clamp(11.5rem, min(${aspect * 20}rem, ${aspect * 48}dvh), 18rem)`,
              maxWidth: "calc(100vw - 32px)",
            }
      }
    >
      <div
        className={cn(
          "relative flex items-center justify-center overflow-hidden rounded-[10px] bg-muted",
          expanded && "h-[75dvh] bg-black",
        )}
        style={
          expanded
            ? undefined
            : { aspectRatio: aspect, minHeight: "5.5rem", maxHeight: "min(20rem,48dvh)" }
        }
      >
        {unavailable ? (
          <span role="status" className="p-2 text-xs text-muted-foreground">
            {t("files.fileUnavailable")}
          </span>
        ) : !url ? (
          <span role="status" className="text-xs">
            {t("common.loading")}
          </span>
        ) : video ? (
          <>
            {/* biome-ignore lint/a11y/useMediaCaption: user media has no separate caption track */}
            <video
              ref={player}
              controls={expanded || nativeControls}
              playsInline
              preload="none"
              src={url}
              poster={cover.url || undefined}
              aria-label={file.name}
              className="absolute inset-0 size-full bg-black object-contain"
              onLoadedMetadata={(event) => {
                const media = event.currentTarget;
                if (media.videoWidth && media.videoHeight)
                  setSize({ width: media.videoWidth, height: media.videoHeight });
                if (Number.isFinite(media.duration)) setDuration(media.duration);
              }}
              onPlay={() => setPlaying(true)}
              onPause={() => setPlaying(false)}
              onTimeUpdate={(event) => setTime(event.currentTarget.currentTime)}
              onError={() => setFailed(true)}
            />
            {!expanded && !nativeControls && (
              <div className="absolute inset-0 flex items-end gap-1 bg-linear-to-t from-black/75 to-transparent to-[3.5rem] p-1.5 text-white">
                <button
                  type="button"
                  aria-label={playing ? t("common.pause") : t("common.play")}
                  onClick={toggle}
                  className="flex size-7 shrink-0 items-center justify-center rounded-full hover:bg-white/20 after:absolute after:inset-0"
                >
                  {playing ? (
                    <Pause className="size-4 fill-current" />
                  ) : (
                    <Play className="size-4 fill-current" />
                  )}
                </button>
                <Input
                  type="range"
                  min={0}
                  max={length}
                  step="0.01"
                  value={time}
                  disabled={!length}
                  aria-label={t("common.seek", { 0: file.name })}
                  className="audio-seek relative h-7 min-w-0 flex-1 cursor-pointer appearance-none bg-transparent [--primary:white] [--border:#ffffff70] [&::-webkit-slider-thumb]:opacity-100 [&::-moz-range-thumb]:opacity-100"
                  style={
                    {
                      "--audio-progress": `${length ? (time / length) * 100 : 0}%`,
                    } as CSSProperties
                  }
                  onChange={(event) => {
                    const media = player.current;
                    if (!media) return;
                    if (!media.readyState) media.preload = "metadata";
                    media.currentTime = event.currentTarget.valueAsNumber;
                    setTime(media.currentTime);
                  }}
                />
                <span className="pointer-events-none flex h-7 items-center whitespace-nowrap text-caption tabular-nums">
                  {mediaClock(time)} / {length ? mediaClock(length) : "—:—"}
                </span>
              </div>
            )}
          </>
        ) : (
          <button
            type="button"
            aria-label={expanded ? t("common.zoomOut") : t("common.zoomIn")}
            className={cn(
              "absolute inset-0 size-full",
              expanded ? "cursor-zoom-out" : "cursor-zoom-in",
            )}
            onClick={() => enlarge(!expanded)}
          >
            <img
              className="size-full object-contain"
              src={url}
              alt={file.name}
              onError={() => setFailed(true)}
              onLoad={(event) => {
                if (!heif)
                  setSize({
                    width: event.currentTarget.naturalWidth,
                    height: event.currentTarget.naturalHeight,
                  });
              }}
            />
          </button>
        )}
        {(expanded || !unavailable) && (
          <button
            type="button"
            aria-label={
              expanded ? t("common.collapse") : t("common.expandWithValue", { 0: file.name })
            }
            className="absolute top-2 right-2 grid size-8 place-items-center rounded-lg bg-black/55 text-white hover:bg-black/75"
            onClick={() => enlarge(!expanded)}
          >
            {expanded ? <X className="size-4" /> : <Maximize className="size-4" />}
          </button>
        )}
      </div>
      <div className="px-1.5 pt-2 pb-1.5 text-left">
        <div className="max-h-20 overflow-y-auto break-all text-sm font-medium leading-5">
          {file.name}
        </div>
        <div className="mt-0.5 flex flex-wrap gap-x-1 text-xs tabular-nums text-muted-foreground">
          {format?.toUpperCase()} · {width && height ? `${width} × ${height} · ` : ""}
          {formatBytes(file.size_bytes)}
        </div>
      </div>
    </div>
  );
}
