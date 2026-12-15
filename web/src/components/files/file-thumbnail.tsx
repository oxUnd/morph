import { useQuery } from "@tanstack/react-query";
import { File, FileAudio, FileImage, FileText, Film, Folder } from "lucide-react";
import { useCallback, useEffect, useRef, useState } from "react";
import { useFileImage } from "@/hooks/use-file-image";
import { useFileMediaInfo } from "@/hooks/use-file-media-info";
import { api } from "@/lib/api";
import { fileKey, isHeif, type ManagedFile } from "@/lib/files";
import { mediaClock } from "@/lib/media-info";
import { cn } from "@/lib/utils";
import { VideoBadge } from "./video-badge";

export function FileThumbnail({
  sessionId,
  file,
  className,
  onImageSize,
  showVideoBadge = true,
  previewVideo = false,
  managerLayout,
}: {
  sessionId: string;
  file: ManagedFile;
  className?: string;
  showVideoBadge?: boolean;
  previewVideo?: boolean;
  managerLayout?: "list" | "grid" | "thumbnails";
  onImageSize?: (size: { width: number; height: number }) => void;
}) {
  const [playing, setPlaying] = useState(false);
  const container = useRef<HTMLSpanElement>(null);
  const [nearby, setNearby] = useState(typeof IntersectionObserver === "undefined");
  const [failedUrl, setFailedUrl] = useState("");
  const image = file.type === "file" && (file.mime.startsWith("image/") || isHeif(file));
  const video = file.type === "file" && file.mime.startsWith("video/");
  const audio = file.type === "file" && file.mime.startsWith("audio/");
  const visible = nearby && managerLayout !== "list";
  const duration = useFileMediaInfo(sessionId, file, !!managerLayout && visible && video).data
    ?.duration_seconds;
  const rendered = isHeif(file) || video || audio;
  const metadata = useQuery({
    queryKey: ["file-thumbnail", sessionId, fileKey(file), file.version ?? file.modified_at],
    queryFn: ({ signal }) => api.fileMeta(sessionId, file, signal),
    enabled: visible && (image || video || audio),
    staleTime: 3000,
    gcTime: 0,
    refetchOnWindowFocus: false,
    retry: false,
  });
  const conversion = useFileImage(
    sessionId,
    metadata.data,
    visible && rendered && !!metadata.data,
    "thumbnail",
  );
  const url = rendered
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
        setNearby(entries.some((entry) => entry.isIntersecting));
      },
      { rootMargin: "160px" },
    );
    observer.observe(container.current);
    return () => observer.disconnect();
  }, []);
  const Icon =
    file.type === "directory"
      ? Folder
      : video
        ? Film
        : image
          ? FileImage
          : audio
            ? FileAudio
            : /^(text\/|application\/(pdf|json))/.test(file.mime)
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
      {(!video || managerLayout) && <Icon className="size-6" />}
      {url && failedUrl !== url && (
        <img
          ref={mediaRef}
          src={url}
          alt=""
          loading="lazy"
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
        (managerLayout ? (
          managerLayout !== "list" && (
            <span className="fm-play">▶{duration != null && ` ${mediaClock(duration)}`}</span>
          )
        ) : (
          <VideoBadge />
        ))}
    </span>
  );
}
