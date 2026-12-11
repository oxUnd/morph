export function MediaPreview({
  name,
  mime,
  url,
  onError,
  compact = false,
}: {
  name: string;
  mime: string;
  url: string;
  onError: () => void;
  compact?: boolean;
}) {
  const fitted = "block h-auto max-h-full w-auto max-w-full flex-none object-contain";
  return (
    <div
      className={`absolute inset-0 flex min-h-0 min-w-0 items-center justify-center overflow-hidden bg-muted/30 ${compact ? "p-1" : "p-4"}`}
    >
      {mime.startsWith("image/") ? (
        <img className={fitted} src={url} alt={name} onError={onError} />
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
