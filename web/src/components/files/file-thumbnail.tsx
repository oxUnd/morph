import { useQuery } from "@tanstack/react-query";
import { File, FileAudio, FileImage, FileText, Film, Folder, Play } from "lucide-react";
import { useCallback, useEffect, useRef, useState } from "react";
import { useFileImage } from "@/hooks/use-file-image";
import { useFileMediaInfo } from "@/hooks/use-file-media-info";
import { api } from "@/lib/api";
import { type FileReference, fileKey, isHeif, type ManagedFile } from "@/lib/files";
import { mediaClock } from "@/lib/media-info";
import type { ThumbnailCache } from "@/lib/thumbnail-cache";
import { cn } from "@/lib/utils";
import { VideoBadge } from "./video-badge";

export function useThumbnailMeta(
  sessionId: string,
  reference: ManagedFile | FileReference,
  enabled: boolean,
  reuseMeta = false,
) {
  const file = "mime" in reference ? reference : undefined;
  return useQuery({
    queryKey: [
      reuseMeta ? "canvas-thumbnail-meta" : "file-thumbnail",
      sessionId,
      fileKey(reference),
      file?.version ?? file?.modified_at,
    ],
    queryFn: ({ signal }) => api.fileMeta(sessionId, reference, signal),
    enabled,
    staleTime: reuseMeta ? 60_000 : 3000,
    gcTime: reuseMeta ? 60_000 : 0,
    refetchOnWindowFocus: false,
    retry: false,
  });
}

function VideoDuration({
  sessionId,
  file,
  visible,
  manager,
}: {
  sessionId: string;
  file: ManagedFile;
  visible: boolean;
  manager: boolean;
}) {
  const duration = useFileMediaInfo(sessionId, file, visible).data?.duration_seconds;
  if (manager)
    return <span className="fm-play">▶{duration != null && ` ${mediaClock(duration)}`}</span>;
  return (
    <span className="absolute bottom-1 right-1 flex items-center gap-0.5 rounded bg-black/65 px-1 py-0.5 text-caption leading-3 tabular-nums text-white">
      <Play className="size-2.5 fill-current" />
      {duration != null && mediaClock(duration)}
    </span>
  );
}

export function FileThumbnail({
  sessionId,
  imageCache,
  file: reference,
  className,
  onImageSize,
  showVideoBadge = true,
  previewVideo = false,
  managerLayout,
}: {
  sessionId: string;
  imageCache?: ThumbnailCache;
  file: ManagedFile | FileReference;
  className?: string;
  showVideoBadge?: boolean | "duration";
  previewVideo?: boolean;
  managerLayout?: "list" | "grid" | "thumbnails";
  onImageSize?: (size: { width: number; height: number }) => void;
}) {
  const [playing, setPlaying] = useState(false);
  const container = useRef<HTMLSpanElement>(null);
  const [nearby, setNearby] = useState(typeof IntersectionObserver === "undefined");
  const [failedUrl, setFailedUrl] = useState("");
  const known = "mime" in reference ? reference : undefined;
  const visible = nearby && managerLayout !== "list";
  const metadata = useThumbnailMeta(
    sessionId,
    reference,
    visible &&
      (!known ||
        (known.type === "file" && (/^(image|video|audio)\//.test(known.mime) || isHeif(known)))),
    !!imageCache && !!known?.version && (known.mime.startsWith("image/") || isHeif(known)),
  );
  const file = known ?? metadata.data;
  const image = file?.type === "file" && (file.mime.startsWith("image/") || isHeif(file));
  const video = file?.type === "file" && file.mime.startsWith("video/");
  const audio = file?.type === "file" && file.mime.startsWith("audio/");
  const rendered = (!!file && isHeif(file)) || video || audio;
  // Owner canvas cards are already virtualized. Once loaded, keep their image
  // element and its source until the viewport actually evicts the card.
  const retain = !!imageCache && image;
  // Unversioned, large and shared images retain their ordinary streaming path.
  const cache =
    image &&
    !rendered &&
    metadata.data?.version &&
    metadata.data.stream_url &&
    metadata.data.size_bytes <= 2 * 1024 * 1024
      ? imageCache
      : undefined;
  const conversion = useFileImage(
    sessionId,
    metadata.data,
    visible && (rendered || !!cache) && !!metadata.data,
    "thumbnail",
    cache,
  );
  const url =
    rendered || (cache && !conversion.isError && conversion.data !== null)
      ? conversion.url
      : visible && metadata.data?.stream_url
        ? api.fileStreamUrl(metadata.data.stream_url, metadata.data.version)
        : "";
  const mediaRef = useCallback(
    (node: HTMLImageElement | null) => {
      if (!node) return;
      /* StrictMode reattaches refs after cleanup without reapplying JSX props. */
      if (url) node.setAttribute("src", url);
      return () => node.removeAttribute("src");
    },
    [url],
  );
  useEffect(() => {
    if (!container.current || typeof IntersectionObserver === "undefined") return;
    const observer = new IntersectionObserver(
      (entries) => {
        const inside = entries.some((entry) => entry.isIntersecting);
        if (retain && !inside) return;
        setNearby(inside);
        if (retain) observer.disconnect();
      },
      { rootMargin: "160px" },
    );
    observer.observe(container.current);
    return () => observer.disconnect();
  }, [retain]);
  const Icon =
    file?.type === "directory"
      ? Folder
      : video
        ? Film
        : image
          ? FileImage
          : audio
            ? FileAudio
            : /^(text\/|application\/(pdf|json))/.test(file?.mime ?? "")
              ? FileText
              : File;
  return (
    <span
      ref={container}
      onMouseEnter={() => {
        if (previewVideo && video && !window.matchMedia("(prefers-reduced-motion: reduce)").matches)
          setPlaying(true);
      }}
      onMouseLeave={() => setPlaying(false)}
      className={cn(
        "relative flex size-14 shrink-0 items-center justify-center overflow-hidden rounded bg-muted text-muted-foreground",
        className,
      )}
      aria-hidden="true"
    >
      {(!video || managerLayout || showVideoBadge !== true) && <Icon className="size-6" />}
      {url && failedUrl !== url && (
        <img
          ref={mediaRef}
          src={url}
          alt=""
          loading={retain ? "eager" : "lazy"}
          decoding="async"
          className="absolute inset-0 size-full bg-muted object-contain"
          onLoad={(event) => {
            const image = event.currentTarget;
            if (image.naturalWidth > 0 && image.naturalHeight > 0)
              onImageSize?.({ width: image.naturalWidth, height: image.naturalHeight });
          }}
          onError={() => setFailedUrl(url)}
        />
      )}
      {playing && nearby && metadata.data?.stream_url && (
        <video
          muted
          autoPlay
          playsInline
          loop
          className="absolute inset-0 size-full object-cover"
          src={api.fileStreamUrl(metadata.data.stream_url, metadata.data.version)}
        />
      )}
      {video &&
        showVideoBadge &&
        !playing &&
        managerLayout !== "list" &&
        (managerLayout || showVideoBadge === "duration" ? (
          <VideoDuration
            sessionId={sessionId}
            file={file}
            visible={visible}
            manager={!!managerLayout}
          />
        ) : (
          <VideoBadge />
        ))}
    </span>
  );
}
