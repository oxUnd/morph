import { useQuery } from "@tanstack/react-query";
import { useLayoutEffect, useState } from "react";
import { api } from "@/lib/api";
import { authHeaders } from "@/lib/auth";
import { fileKey, isHeif, type ManagedFile, supportsThumbnail } from "@/lib/files";
import { mediaImages } from "@/lib/media-image";
import type { ThumbnailCache } from "@/lib/thumbnail-cache";

export function useFileImage(
  sessionId: string,
  file: ManagedFile | undefined,
  enabled: boolean,
  size: "thumbnail" | "preview",
  cache?: ThumbnailCache,
) {
  const source =
    cache && file?.stream_url && file.version
      ? api.thumbnailUrl(file.stream_url, file.version, 512)
      : undefined;
  const conversion = useQuery({
    queryKey: [
      cache ? "canvas-thumbnail" : "file-image",
      sessionId,
      file ? fileKey(file) : "",
      file?.version ?? file?.modified_at,
      size,
    ],
    initialData: () => (source ? cache?.peek(source) : undefined),
    queryFn: ({ signal }) => {
      if (!file) return null;
      if (cache && source) return cache.load(source, signal);
      if (size === "thumbnail" && supportsThumbnail(file)) {
        const url = file.stream_url
          ? api.thumbnailUrl(file.stream_url, file.version, 256)
          : `${api.fileContentUrl(sessionId, file, file.version)}&thumbnail=256`;
        return fetch(url, { signal, headers: authHeaders() }).then((response) =>
          response.ok ? response.blob() : null,
        );
      }
      return mediaImages.decode(
        {
          kind: isHeif(file) ? "heif" : file.mime.startsWith("video/") ? "video" : "audio",
          url: file.stream_url
            ? api.fileStreamUrl(file.stream_url, file.version)
            : api.fileContentUrl(sessionId, file, file.version),
          mime: file.mime,
          bytes: file.size_bytes,
          size: size === "thumbnail" ? 256 : 2048,
          headers: authHeaders(),
        },
        signal,
      );
    },
    enabled: enabled && !!file,
    staleTime: Infinity,
    gcTime: 0,
    retry: false,
  });
  const [url, setUrl] = useState("");
  useLayoutEffect(() => {
    if (!enabled || !conversion.data) {
      setUrl("");
      return;
    }
    if (source && cache) {
      const image = cache.acquire(source, conversion.data);
      setUrl(image.src);
      return image.release;
    }
    const next = URL.createObjectURL(conversion.data);
    setUrl(next);
    return () => URL.revokeObjectURL(next);
  }, [enabled, conversion.data, cache, source]);
  return { ...conversion, url };
}
