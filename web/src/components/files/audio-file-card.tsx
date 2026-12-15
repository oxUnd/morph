import * as Popover from "@radix-ui/react-popover";
import { FolderOpen, MoreHorizontal } from "lucide-react";
import { type RefObject, useState } from "react";
import { Button } from "@/components/ui/button";
import { PopoverContent } from "@/components/ui/popover";
import { useFileMediaInfo } from "@/hooks/use-file-media-info";
import { useMessages } from "@/i18n";
import { useFileManager } from "@/lib/file-context";
import type { ManagedFile, MediaInfo } from "@/lib/files";
import {
  audioFormat,
  mediaAudioCodec,
  mediaBitRate,
  mediaChannels,
  mediaDuration,
  mediaSampleRate,
} from "@/lib/media-info";
import { formatBytes } from "@/lib/utils";
import { AudioPlayer } from "./audio-player";
import { FileActions } from "./file-actions";

export function AudioFileCard({
  sessionId,
  file,
  url,
  title,
  nearby,
  cardRef,
}: {
  sessionId: string;
  file: ManagedFile;
  url: string;
  title: string;
  nearby: boolean;
  cardRef: RefObject<HTMLSpanElement | null>;
}) {
  const t = useMessages();

  const manager = useFileManager();
  const [open, setOpen] = useState(false);
  const query = useFileMediaInfo(sessionId, file, nearby);
  const [measured, setMeasured] = useState<MediaInfo>();
  const info = { ...measured, ...query.data };
  const rate = mediaSampleRate(info.audio_sample_rate);
  const channels = mediaChannels(info.audio_channels);
  const codec = info.audio_codec && mediaAudioCodec(info.audio_codec);
  const bitrate = mediaBitRate(info.audio_bit_rate);
  const depth =
    info.audio_bit_depth && info.audio_bit_depth > 0 ? `${info.audio_bit_depth}-bit` : "";
  const duration = mediaDuration(info.duration_seconds);
  return (
    <span
      ref={cardRef}
      data-media-card="audio"
      className="@container/file my-3 block w-full min-w-0 max-w-xl rounded-xl border border-border bg-card p-3 @min-[440px]/chat:p-4"
    >
      <AudioPlayer
        key={url}
        name={file.name}
        title={title}
        url={url}
        duration={info.duration_seconds}
        onInfo={setMeasured}
        metadata={
          <>
            {audioFormat(file.mime)}
            <span className="px-1.5">·</span>
            {formatBytes(file.size_bytes)}
            {rate && (
              <>
                <span className="px-1.5">·</span>
                {rate}
              </>
            )}
          </>
        }
        actions={
          <Popover.Root open={open} onOpenChange={setOpen}>
            <Popover.Trigger asChild>
              <Button
                size="icon-compact"
                variant="ghost"
                className="shrink-0"
                aria-label={t("files.audioActionsFor", { 0: file.name })}
                title={t("common.audioActions")}
              >
                <MoreHorizontal className="size-4" />
              </Button>
            </Popover.Trigger>
            <PopoverContent
              side="bottom"
              align="end"
              sideOffset={6}
              className="w-[min(18rem,calc(100vw-24px))] p-2"
              aria-label={t("files.actionsAndDetails", { 0: file.name })}
            >
              <Popover.Close asChild>
                <Button
                  size="sm"
                  variant="ghost"
                  className="w-full justify-start px-2"
                  onClick={() => manager?.open(file)}
                >
                  <FolderOpen />
                  {t("common.openFile")}
                </Button>
              </Popover.Close>
              <FileActions file={file} menu onAction={() => setOpen(false)} />
              <span className="my-2 block border-t border-border" />
              <dl className="grid grid-cols-[auto_minmax(0,1fr)] gap-x-3 gap-y-2 px-2 pb-2 text-xs [&_dt]:text-muted-foreground [&_dd]:break-words [&_dd]:[overflow-wrap:anywhere]">
                <dt>{t("common.file")}</dt>
                <dd>{file.name}</dd>
                {duration && (
                  <>
                    <dt>{t("common.duration")}</dt>
                    <dd>{mediaDuration(info.duration_seconds)}</dd>
                  </>
                )}
                {codec && (
                  <>
                    <dt>{t("common.codec")}</dt>
                    <dd>{codec}</dd>
                  </>
                )}
                {rate && (
                  <>
                    <dt>{t("common.sampleRate")}</dt>
                    <dd>{rate}</dd>
                  </>
                )}
                {channels && (
                  <>
                    <dt>{t("common.channels")}</dt>
                    <dd>{channels}</dd>
                  </>
                )}
                {bitrate && (
                  <>
                    <dt>{t("common.bitrate")}</dt>
                    <dd>{bitrate}</dd>
                  </>
                )}
                {depth && (
                  <>
                    <dt>{t("common.bitDepth")}</dt>
                    <dd>{depth}</dd>
                  </>
                )}
              </dl>
              {query.isError && (
                <Button
                  size="sm"
                  variant="outline"
                  className="m-2"
                  disabled={query.isFetching}
                  onClick={() => void query.refetch()}
                >
                  {t("files.retryMediaDetails")}
                </Button>
              )}
            </PopoverContent>
          </Popover.Root>
        }
      />
    </span>
  );
}
