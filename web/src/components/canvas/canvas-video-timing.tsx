import VideoTiming, { type VideoTimingProps } from "@/components/files/video-timing";
import { useFileMediaInfo } from "@/hooks/use-file-media-info";
import { useManagedFile } from "@/hooks/use-managed-file";
import type { ManagedFile } from "@/lib/files";

export default function CanvasVideoTiming({
  sessionId,
  file,
  compact,
  ...controls
}: Pick<VideoTimingProps, "start" | "length" | "disabled" | "onChange" | "onBlocked"> & {
  sessionId: string;
  file: ManagedFile;
  compact: boolean;
}) {
  const { metadata, streamUrl, objectUrl, content } = useManagedFile(sessionId, file);
  const src = streamUrl || objectUrl;
  const info = useFileMediaInfo(sessionId, file, true).data;
  const unavailable =
    metadata.isError ||
    content.isError ||
    (metadata.data && file.version && metadata.data.version !== file.version) ||
    (metadata.data && !src && !content.isFetching && !content.data);
  return (
    <VideoTiming
      {...controls}
      name={file.name}
      src={src}
      info={info}
      unavailable={!!unavailable}
      layout={compact ? "inspector" : "sheet"}
    />
  );
}
