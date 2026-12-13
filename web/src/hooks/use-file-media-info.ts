import { useQuery } from "@tanstack/react-query";
import { api } from "@/lib/api";
import { fileKey, type ManagedFile } from "@/lib/files";
import { mediaInfoRequests } from "@/lib/media-info";

export function useFileMediaInfo(
  sessionId: string,
  file: ManagedFile,
  enabled: boolean,
  canvasItemId?: string,
) {
  return useQuery({
    queryKey: [
      "file-media",
      sessionId,
      fileKey(file),
      file.version ?? file.modified_at,
      ...(canvasItemId ? ["canvas", canvasItemId] : []),
    ],
    queryFn: ({ signal }) =>
      mediaInfoRequests.run(() => api.fileMediaInfo(sessionId, file, signal), signal),
    enabled: enabled && !canvasItemId,
    staleTime: Infinity,
    refetchOnWindowFocus: false,
    retry: false,
  });
}
