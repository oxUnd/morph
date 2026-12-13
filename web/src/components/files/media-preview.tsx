import type { MediaInfo } from "@/lib/files";
import { AudioPreview } from "./audio-player";
import { ImagePreview } from "./image-preview";

export function MediaPreview({
  name,
  mime,
  url,
  onError,
  compact = false,
  onInfo,
  interactive = false,
}: {
  name: string;
  mime: string;
  url: string;
  onError: () => void;
  compact?: boolean;
  onInfo?: (info: MediaInfo) => void;
  interactive?: boolean;
}) {
  const fitted = "block h-auto max-h-full w-auto max-w-full flex-none object-contain";
  if (interactive && mime.startsWith("image/"))
    return <ImagePreview name={name} url={url} onError={onError} onInfo={onInfo} />;
  if (interactive && mime.startsWith("audio/"))
    return <AudioPreview name={name} mime={mime} url={url} onInfo={onInfo} />;
  return (
    <div
      className={`absolute inset-0 flex min-h-0 min-w-0 items-center justify-center overflow-hidden bg-muted/30 ${compact ? "p-1" : "p-4"}`}
    >
      {mime.startsWith("image/") ? (
        <img
          className={fitted}
          src={url}
          alt={name}
          onError={onError}
          onLoad={(event) =>
            onInfo?.({
              width: event.currentTarget.naturalWidth,
              height: event.currentTarget.naturalHeight,
            })
          }
        />
      ) : mime.startsWith("video/") ? (
        // biome-ignore lint/a11y/useMediaCaption: generated video does not ship captions
        <video
          aria-label={name}
          src={url}
          controls
          playsInline
          preload="metadata"
          className={fitted}
          onError={onError}
          onLoadedMetadata={(event) => {
            const video = event.currentTarget;
            onInfo?.({
              width: video.videoWidth,
              height: video.videoHeight,
              duration_seconds: video.duration,
            });
          }}
        />
      ) : (
        // biome-ignore lint/a11y/useMediaCaption: generated audio does not ship captions
        <audio
          aria-label={name}
          src={url}
          controls
          preload="metadata"
          className="block w-full min-w-0 max-w-md flex-none"
          onError={onError}
        />
      )}
    </div>
  );
}
