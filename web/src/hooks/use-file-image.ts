import { useQuery } from "@tanstack/react-query";
import { useEffect, useState } from "react";
import { api } from "@/lib/api";
import { authHeaders } from "@/lib/auth";
import { fileKey, isHeif, type ManagedFile } from "@/lib/files";
import { mediaImages } from "@/lib/media-image";

export function useFileImage(
  sessionId: string,
  file: ManagedFile | undefined,
  enabled: boolean,
  size: "thumbnail" | "preview",
) {
  const conversion = useQuery({
    queryKey: [
      "file-image",
      sessionId,
      file ? fileKey(file) : "",
      file?.version ?? file?.modified_at,
      size,
    ],
    queryFn: ({ signal }) => {
      if (!file) return null;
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
  useEffect(() => {
    if (!enabled || !conversion.data) {
      setUrl("");
      return;
    }
    const next = URL.createObjectURL(conversion.data);
    setUrl(next);
    return () => URL.revokeObjectURL(next);
  }, [enabled, conversion.data]);
  return { ...conversion, url };
}
