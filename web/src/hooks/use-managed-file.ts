import { useQuery } from "@tanstack/react-query";
import { useEffect, useState } from "react";
import { api } from "@/lib/api";
import { type FileReference, fileKey, PREVIEW_MAX_BYTES } from "@/lib/files";

export function useManagedFile(sessionId: string, reference: FileReference) {
  const metadata = useQuery({
    queryKey: ["file", sessionId, fileKey(reference), "meta"],
    queryFn: () => api.fileMeta(sessionId, reference),
    staleTime: 3000,
    retry: false,
  });
  const content = useQuery({
    queryKey: ["file", sessionId, fileKey(reference), "content", metadata.data?.modified_at],
    queryFn: () => api.fileContent(sessionId, reference, true),
    enabled:
      !!metadata.data &&
      metadata.data.type === "file" &&
      metadata.data.size_bytes <= PREVIEW_MAX_BYTES,
    staleTime: 3000,
    retry: false,
  });
  const [objectUrl, setObjectUrl] = useState("");
  useEffect(() => {
    if (!content.data) {
      setObjectUrl("");
      return;
    }
    const url = URL.createObjectURL(content.data);
    setObjectUrl(url);
    return () => URL.revokeObjectURL(url);
  }, [content.data]);
  return { metadata, content, objectUrl };
}
