import { useQuery } from "@tanstack/react-query";
import { File, FileAudio, FileImage, FileText, FileVideo, Folder } from "lucide-react";
import { useCallback, useEffect, useRef, useState } from "react";
import { api } from "@/lib/api";
import { fileKey, type ManagedFile } from "@/lib/files";

export function FileThumbnail({ sessionId, file }: { sessionId: string; file: ManagedFile }) {
  const container = useRef<HTMLSpanElement>(null);
  const [nearby, setNearby] = useState(typeof IntersectionObserver === "undefined");
  const [failedUrl, setFailedUrl] = useState("");
  const mediaRef = useCallback((node: HTMLImageElement | HTMLVideoElement | null) => {
    if (!node) return;
    return () => {
      if (node instanceof HTMLVideoElement) node.pause();
      node.removeAttribute("src");
      if (node instanceof HTMLVideoElement) node.load();
    };
  }, []);
  const image = file.type === "file" && file.mime.startsWith("image/");
  const video = file.type === "file" && file.mime.startsWith("video/");
  const metadata = useQuery({
    queryKey: ["file-thumbnail", sessionId, fileKey(file), file.version ?? file.modified_at],
    queryFn: ({ signal }) => api.fileMeta(sessionId, file, signal),
    enabled: nearby && (image || video),
    staleTime: 3000,
    gcTime: 0,
    refetchOnWindowFocus: false,
    retry: false,
  });
  const url =
    nearby && metadata.data?.stream_url
      ? api.fileStreamUrl(metadata.data.stream_url, metadata.data.version)
      : "";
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
      : image
        ? FileImage
        : video
          ? FileVideo
          : file.mime.startsWith("audio/")
            ? FileAudio
            : /^(text\/|application\/(pdf|json))/.test(file.mime)
              ? FileText
              : File;
  return (
    <span
      ref={container}
      className="relative flex size-14 shrink-0 items-center justify-center overflow-hidden rounded bg-muted text-muted-foreground"
      aria-hidden="true"
    >
      <Icon className="size-6" />
      {url &&
        failedUrl !== url &&
        (image ? (
          <img
            ref={mediaRef}
            src={url}
            alt=""
            loading="lazy"
            decoding="async"
            className="absolute inset-0 size-full bg-muted object-contain"
            onError={() => setFailedUrl(url)}
          />
        ) : video ? (
          <video
            ref={mediaRef}
            src={`${url}#t=0.1`}
            muted
            playsInline
            preload="metadata"
            className="absolute inset-0 size-full bg-muted object-contain"
            onError={() => setFailedUrl(url)}
          />
        ) : null)}
    </span>
  );
}
