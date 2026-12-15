import * as Popover from "@radix-ui/react-popover";
import { Info } from "lucide-react";
import { useId } from "react";
import { Button } from "@/components/ui/button";
import { CloseButton } from "@/components/ui/close-button";
import { PopoverContent } from "@/components/ui/popover";
import { useFileMediaInfo } from "@/hooks/use-file-media-info";
import { useMessages } from "@/i18n";
import type { ManagedFile, MediaInfo } from "@/lib/files";
import {
  mediaAspectRatio,
  mediaAudioCodec,
  mediaBitRate,
  mediaChannels,
  mediaCodec,
  mediaDuration,
  mediaFrameRate,
  mediaSampleRate,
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
  const t = useMessages();

  const title = useId();
  const query = useFileMediaInfo(sessionId, file, enabled, canvasItemId);
  const info = query.data ?? measured;
  const video = file.mime.startsWith("video/");
  const sound = file.mime.startsWith("audio/");
  const dimensions = !sound && (info?.width ?? 0) > 0 && (info?.height ?? 0) > 0;
  const ratio = dimensions && info && mediaAspectRatio(info);
  const duration = (video || sound) && info && mediaDuration(info.duration_seconds);
  const rate = video && info && mediaFrameRate(info.frame_rate);
  const codec = video && info?.video_codec && mediaCodec(info.video_codec);
  const sampleRate = info && mediaSampleRate(info.audio_sample_rate);
  const channels = info && mediaChannels(info.audio_channels);
  const bitRate = info && mediaBitRate(info.audio_bit_rate);
  const bitDepth =
    info?.audio_bit_depth && Number.isSafeInteger(info.audio_bit_depth) && info.audio_bit_depth > 0
      ? `${info.audio_bit_depth}-bit`
      : "";
  const audio = sound
    ? info?.audio_codec
      ? mediaAudioCodec(info.audio_codec)
      : ""
    : video && info?.has_audio !== undefined
      ? info.has_audio
        ? t("common.audioWithValue", {
            0: info.audio_codec ? mediaAudioCodec(info.audio_codec) : "",
          }).trim()
        : t("common.noAudio")
      : "";
  return (
    <span
      role="note"
      aria-label={t("files.mediaDetails", { 0: file.name })}
      className={
        viewer
          ? "contents"
          : "mt-1.5 flex min-w-0 flex-wrap items-center gap-x-3 gap-y-1 text-xs text-muted-foreground"
      }
    >
      {info ? (
        <>
          {dimensions && (
            <span className="inline-flex flex-wrap items-baseline gap-x-2 gap-y-1 tabular-nums">
              {ratio && (
                <span
                  className="font-semibold text-foreground"
                  title={t("files.displayAspectRatio")}
                >
                  {ratio}
                </span>
              )}
              <span className="whitespace-nowrap">
                {info?.width} × {info?.height}
              </span>
            </span>
          )}
          {(duration || rate) && (
            <span className="inline-flex items-baseline gap-2 whitespace-nowrap tabular-nums">
              {duration && <span>{duration}</span>}
              {rate && <span title={t("files.averageFrameRate")}>{rate}</span>}
            </span>
          )}
          {sound && (sampleRate || channels) && (
            <span className="inline-flex items-baseline gap-2 whitespace-nowrap">
              {sampleRate && <span>{sampleRate}</span>}
              {channels && <span>{channels}</span>}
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
          <span title={t("files.theServerCouldNotReadTheseMediaHeaders")}>
            {t("files.mediaDetailsUnavailable")}
          </span>
        ) : enabled ? (
          <span>{t("files.readingMediaDetails")}</span>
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
                className="shrink-0"
                aria-label={t("files.mediaInformation")}
                title={t("files.mediaInformation")}
              >
                <Info />
              </Button>
            </Popover.Trigger>
            <PopoverContent
              aria-labelledby={title}
              side="bottom"
              align="start"
              className="w-[min(19rem,calc(100vw-24px))] p-3 text-sm"
            >
              <div className="mb-2 flex items-center justify-between gap-2">
                <h3 id={title} className="font-medium">
                  {t("files.mediaInformation")}
                </h3>
                <Popover.Close asChild>
                  <CloseButton aria-label={t("files.closeMediaInformation")} />
                </Popover.Close>
              </div>
              <dl className="grid grid-cols-[auto_minmax(0,1fr)] gap-x-4 gap-y-2 text-xs [&_dt]:text-muted-foreground [&_dd]:break-words">
                <dt>{t("common.file")}</dt>
                <dd>{file.name}</dd>
                <dt>{t("common.format")}</dt>
                <dd>{file.mime}</dd>
                <dt>{t("common.size")}</dt>
                <dd>{formatBytes(file.size_bytes)}</dd>
                {dimensions && (
                  <>
                    <dt>{t("common.dimensions")}</dt>
                    <dd>
                      {info?.width} × {info?.height}
                    </dd>
                  </>
                )}
                {ratio && (
                  <>
                    <dt>{t("common.aspectRatio")}</dt>
                    <dd>{ratio}</dd>
                  </>
                )}
                {duration && (
                  <>
                    <dt>{t("common.duration")}</dt>
                    <dd>{duration}</dd>
                  </>
                )}
                {rate && (
                  <>
                    <dt>{t("files.averageFrameRate")}</dt>
                    <dd>{rate}</dd>
                  </>
                )}
                {codec && (
                  <>
                    <dt>{t("common.videoCodec")}</dt>
                    <dd>{codec}</dd>
                  </>
                )}
                {audio && (
                  <>
                    <dt>{t("common.audio")}</dt>
                    <dd>{audio}</dd>
                  </>
                )}
                {sampleRate && (
                  <>
                    <dt>{t("common.sampleRate")}</dt>
                    <dd>{sampleRate}</dd>
                  </>
                )}
                {channels && (
                  <>
                    <dt>{t("common.channels")}</dt>
                    <dd>{channels}</dd>
                  </>
                )}
                {bitRate && (
                  <>
                    <dt>{t("common.audioBitrate")}</dt>
                    <dd>{bitRate}</dd>
                  </>
                )}
                {bitDepth && (
                  <>
                    <dt>{t("common.bitDepth")}</dt>
                    <dd>{bitDepth}</dd>
                  </>
                )}
              </dl>
              {!query.data && (
                <p role="status" className="mt-3 text-xs text-muted-foreground">
                  {query.isFetching
                    ? t("files.readingMediaDetails")
                    : info
                      ? t("files.showingBrowserMeasurementsSomeFileDetailsAreUnavailable")
                      : t("files.mediaDetailsUnavailablePreviewAndDownloadRemainAvailable")}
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
                  {t("files.retryMediaDetails")}
                </Button>
              )}
            </PopoverContent>
          </Popover.Root>
        </span>
      )}
    </span>
  );
}
