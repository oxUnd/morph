import * as Popover from "@radix-ui/react-popover";
import { useQuery } from "@tanstack/react-query";
import { Info, X } from "lucide-react";
import { useId } from "react";
import { Button } from "@/components/ui/button";
import { api } from "@/lib/api";
import { fileKey, type ManagedFile, type MediaInfo } from "@/lib/files";
import {
  mediaAspectRatio,
  mediaCodec,
  mediaDuration,
  mediaFrameRate,
  mediaInfoRequests,
} from "@/lib/media-info";
import { formatBytes } from "@/lib/utils";

export function FileMediaDetails({
  sessionId,
  file,
  enabled,
  measured,
  canvasItemId,
  viewer = false,
}: {
  sessionId: string;
  file: ManagedFile;
  enabled: boolean;
  measured?: MediaInfo;
  canvasItemId?: string;
  viewer?: boolean;
}) {
  const title = useId();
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
  const duration = video && info && mediaDuration(info.duration_seconds);
  const rate = video && info && mediaFrameRate(info.frame_rate);
  const codec = video && info?.video_codec && mediaCodec(info.video_codec);
  const audio =
    video && info?.has_audio !== undefined
      ? info.has_audio
        ? `${info.audio_codec?.toUpperCase() ?? ""} audio`.trim()
        : "No audio"
      : "";
  return (
    <span
      role="note"
      aria-label={`${file.name} media details`}
      className={
        viewer
          ? "contents"
          : "mt-1.5 flex min-w-0 flex-wrap items-center gap-x-3 gap-y-1 text-xs text-muted-foreground"
      }
    >
      {info ? (
        <>
          <span className="inline-flex flex-wrap items-baseline gap-x-2 gap-y-1 tabular-nums">
            {ratio && (
              <span className="font-semibold text-foreground" title="Display aspect ratio">
                {ratio}
              </span>
            )}
            <span className="whitespace-nowrap">
              {info.width} × {info.height}
            </span>
          </span>
          {(duration || rate) && (
            <span className="inline-flex items-baseline gap-2 whitespace-nowrap tabular-nums">
              {duration && <span>{duration}</span>}
              {rate && <span title="Average frame rate">{rate}</span>}
            </span>
          )}
          {!viewer && (codec || audio) && (
            <span className="inline-flex flex-wrap gap-x-2 gap-y-1">
              {codec && <span>{codec}</span>}
              {audio && <span className="whitespace-nowrap">{audio}</span>}
            </span>
          )}
        </>
      ) : !viewer ? (
        query.isError ? (
          <span title="The server could not read these media headers.">
            Media details unavailable
          </span>
        ) : enabled ? (
          <span>Reading media details…</span>
        ) : null
      ) : null}
      {viewer && (
        <span className="inline-flex items-center gap-1 whitespace-nowrap">
          <span className="whitespace-nowrap tabular-nums">{formatBytes(file.size_bytes)}</span>
          <Popover.Root>
            <Popover.Trigger asChild>
              <Button
                size="icon-sm"
                variant="ghost"
                className="size-8 shrink-0"
                aria-label="Media information"
                title="Media information"
              >
                <Info />
              </Button>
            </Popover.Trigger>
            <Popover.Portal>
              <Popover.Content
                aria-labelledby={title}
                side="bottom"
                align="start"
                sideOffset={8}
                collisionPadding={12}
                className="z-50 max-h-[var(--radix-popover-content-available-height)] w-[min(19rem,calc(100vw-24px))] overflow-auto rounded-xl border border-border bg-popover p-3 text-sm text-foreground shadow-lg"
              >
                <div className="mb-2 flex items-center justify-between gap-2">
                  <h3 id={title} className="font-medium">
                    Media information
                  </h3>
                  <Popover.Close asChild>
                    <Button size="icon-sm" variant="ghost" aria-label="Close media information">
                      <X />
                    </Button>
                  </Popover.Close>
                </div>
                <dl className="grid grid-cols-[auto_minmax(0,1fr)] gap-x-4 gap-y-2 text-xs [&_dt]:text-muted-foreground [&_dd]:break-words">
                  <dt>File</dt>
                  <dd>{file.name}</dd>
                  <dt>Format</dt>
                  <dd>{file.mime}</dd>
                  <dt>Size</dt>
                  <dd>{formatBytes(file.size_bytes)}</dd>
                  {info && (
                    <>
                      <dt>Dimensions</dt>
                      <dd>
                        {info.width} × {info.height}
                      </dd>
                    </>
                  )}
                  {ratio && (
                    <>
                      <dt>Aspect ratio</dt>
                      <dd>{ratio}</dd>
                    </>
                  )}
                  {duration && (
                    <>
                      <dt>Duration</dt>
                      <dd>{duration}</dd>
                    </>
                  )}
                  {rate && (
                    <>
                      <dt>Average frame rate</dt>
                      <dd>{rate}</dd>
                    </>
                  )}
                  {codec && (
                    <>
                      <dt>Video codec</dt>
                      <dd>{codec}</dd>
                    </>
                  )}
                  {audio && (
                    <>
                      <dt>Audio</dt>
                      <dd>{audio}</dd>
                    </>
                  )}
                </dl>
                {!query.data && (
                  <p role="status" className="mt-3 text-xs text-muted-foreground">
                    {query.isFetching
                      ? "Reading media details…"
                      : info
                        ? "Showing browser measurements. Some file details are unavailable."
                        : "Media details unavailable. Preview and download remain available."}
                  </p>
                )}
                {enabled && !canvasItemId && query.isError && (
                  <Button
                    size="sm"
                    variant="outline"
                    className="mt-3"
                    disabled={query.isFetching}
                    onClick={() => void query.refetch()}
                  >
                    Retry media details
                  </Button>
                )}
              </Popover.Content>
            </Popover.Portal>
          </Popover.Root>
        </span>
      )}
    </span>
  );
}
