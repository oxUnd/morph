import { useQuery } from "@tanstack/react-query";
import { api } from "@/lib/api";
import { fileKey, type ManagedFile, type MediaInfo } from "@/lib/files";
import {
  mediaAspectRatio,
  mediaCodec,
  mediaDuration,
  mediaFrameRate,
  mediaInfoRequests,
} from "@/lib/media-info";

export function FileMediaDetails({
  sessionId,
  file,
  enabled,
  measured,
  canvasItemId,
}: {
  sessionId: string;
  file: ManagedFile;
  enabled: boolean;
  measured?: MediaInfo;
  canvasItemId?: string;
}) {
  const query = useQuery({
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
  const info = query.data ?? measured;
  const video = file.mime.startsWith("video/");
  const ratio = info && mediaAspectRatio(info);
  return (
    <span
      role="note"
      aria-label={`${file.name} media details`}
      className="mt-1.5 flex min-w-0 flex-wrap items-center gap-x-2 gap-y-1 text-xs text-muted-foreground"
    >
      {info ? (
        <>
          {ratio && (
            <span
              className="rounded border border-primary/15 bg-primary/5 px-1.5 py-0.5 font-medium tabular-nums text-primary"
              title="Display aspect ratio"
            >
              {ratio}
            </span>
          )}
          <span className="tabular-nums">
            {info.width} × {info.height}
          </span>
          {video && (
            <>
              {mediaDuration(info.duration_seconds) && (
                <span className="tabular-nums">{mediaDuration(info.duration_seconds)}</span>
              )}
              {mediaFrameRate(info.frame_rate) && (
                <span className="tabular-nums" title="Average frame rate">
                  {mediaFrameRate(info.frame_rate)}
                </span>
              )}
              {info.video_codec && <span>{mediaCodec(info.video_codec)}</span>}
              {info.has_audio !== undefined && (
                <span>
                  {info.has_audio
                    ? `${info.audio_codec?.toUpperCase() ?? ""} audio`.trim()
                    : "No audio"}
                </span>
              )}
            </>
          )}
        </>
      ) : query.isError ? (
        <span title="The server could not read these media headers.">
          Media details unavailable
        </span>
      ) : enabled ? (
        <span>Reading media details…</span>
      ) : null}
    </span>
  );
}
