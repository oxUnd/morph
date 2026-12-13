import { useQuery } from "@tanstack/react-query";
import { useEffect, useState } from "react";
import { api } from "@/lib/api";
import {
  type CanvasFileSource,
  type FileReference,
  fileKey,
  isHeif,
  PREVIEW_MAX_BYTES,
} from "@/lib/files";
import { useFileImage } from "./use-file-image";

export function useManagedFile(
  sessionId: string,
  reference: FileReference,
  options: {
    preview?: boolean;
    collapseGenerated?: boolean;
    collapseImages?: boolean;
    collapseVideos?: boolean;
    thumbnail?: boolean;
    canvasFile?: CanvasFileSource;
    inlineAudio?: boolean;
  } = {},
) {
  const canvas = options.canvasFile;
  const identity = canvas ? `canvas:${canvas.itemId}:${fileKey(canvas.file)}` : fileKey(reference);
  const metadata = useQuery({
    queryKey: ["file", sessionId, identity, "meta", ...(canvas ? [canvas.file] : [])],
    queryFn: async () =>
      canvas ? { ...canvas.file, stream_url: undefined } : api.fileMeta(sessionId, reference),
    staleTime: 3000,
    retry: false,
    ...(canvas ? { gcTime: 0 } : {}),
  });
  const file = metadata.data;
  const heif = !canvas && !!file && isHeif(file);
  const nativeMedia = heif || /^(image|video|audio)\//.test(file?.mime ?? "");
  const inlineAudio = !!(options.inlineAudio && file?.mime.startsWith("audio/") && file.stream_url);
  const preview =
    inlineAudio ||
    (options.preview !== false &&
      !(options.collapseGenerated && file?.generation) &&
      !(options.collapseImages && file?.mime.startsWith("image/")) &&
      !(options.collapseVideos && file?.mime.startsWith("video/")));
  const streamUrl =
    preview && !heif && nativeMedia && file?.stream_url
      ? api.fileStreamUrl(file.stream_url, file.version)
      : "";
  const conversion = useFileImage(sessionId, file, heif && preview, "preview");
  const content = useQuery({
    queryKey: [
      "file",
      sessionId,
      identity,
      "content",
      metadata.data?.version ?? metadata.data?.modified_at,
    ],
    queryFn: ({ signal }) =>
      canvas
        ? api.canvasFile(sessionId, canvas.itemId, signal)
        : api.fileContent(sessionId, reference, true),
    enabled:
      !streamUrl &&
      !heif &&
      (preview ||
        (options.thumbnail &&
          /^image\/(png|jpeg|gif|webp)$/.test(metadata.data?.mime ?? "") &&
          (metadata.data?.size_bytes ?? Infinity) <= 2 * 1024 * 1024)) &&
      !!metadata.data &&
      metadata.data.type === "file" &&
      metadata.data.size_bytes <= PREVIEW_MAX_BYTES,
    staleTime: Number.POSITIVE_INFINITY,
    retry: false,
    ...(canvas ? { gcTime: 0 } : {}),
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
  return {
    metadata,
    content: heif ? conversion : content,
    objectUrl: heif ? conversion.url : objectUrl,
    streamUrl,
  };
}
