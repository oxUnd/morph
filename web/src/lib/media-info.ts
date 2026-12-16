import { msg } from "@/i18n";
import type { MediaInfo } from "./files";

export function mediaAspectRatio(info: MediaInfo) {
  let width = info.aspect_width ?? info.width ?? 0;
  let height = info.aspect_height ?? info.height ?? 0;
  if (!Number.isFinite(width) || !Number.isFinite(height) || width <= 0 || height <= 0) return "";
  if (!Number.isSafeInteger(width) || !Number.isSafeInteger(height))
    return `${Number((width / height).toFixed(3))}:1`;
  while (height) [width, height] = [height, width % height];
  return `${(info.aspect_width ?? info.width ?? 0) / width}:${(info.aspect_height ?? info.height ?? 0) / width}`;
}

export function audioFormat(mime: string) {
  return (
    (
      {
        "audio/mpeg": "MP3",
        "audio/mp4": "M4A",
        "audio/ogg": "Ogg",
        "audio/webm": msg("common.webmAudio"),
      } as Record<string, string>
    )[mime] ??
    mime.split("/")[1]?.toUpperCase() ??
    msg("common.audio")
  );
}

export function mediaAudioCodec(codec: string) {
  if (codec.startsWith("pcm_")) return "PCM";
  return (
    ({ opus: "Opus", vorbis: "Vorbis" } as Record<string, string>)[codec] ?? codec.toUpperCase()
  );
}

export function mediaSampleRate(rate?: number) {
  return rate && Number.isFinite(rate) && rate > 0 ? `${Number((rate / 1000).toFixed(3))} kHz` : "";
}

export function mediaChannels(channels?: number) {
  if (!channels || !Number.isSafeInteger(channels) || channels < 1) return "";
  return channels === 1
    ? msg("common.mono")
    : channels === 2
      ? msg("common.stereo")
      : msg("common.channelsWithValue", { 0: channels });
}

export function mediaBitRate(rate?: number) {
  return rate && Number.isFinite(rate) && rate > 0
    ? `${Number((rate / 1000).toFixed(1))} kbps`
    : "";
}

export function mediaFrameRate(rate?: number) {
  return typeof rate === "number" && Number.isFinite(rate) && rate > 0
    ? `${Number(rate.toFixed(2))} fps`
    : "";
}

export function mediaDuration(seconds?: number) {
  if (!seconds || !Number.isFinite(seconds) || seconds <= 0) return "";
  return msg("common.sWithValue", { 0: Number(seconds.toFixed(2)) });
}

export function mediaCodec(codec: string) {
  return (
    ({ h264: "H.264", hevc: "HEVC", av1: "AV1", vp9: "VP9", vp8: "VP8" } as Record<string, string>)[
      codec
    ] ?? codec.toUpperCase()
  );
}

export class MediaInfoQueue {
  constructor(
    private concurrency = 2,
    private capacity = 64,
  ) {}
  private pending: (() => void)[] = [];
  private active = 0;

  run<T>(work: () => Promise<T>, signal: AbortSignal): Promise<T> {
    return new Promise((resolve, reject) => {
      if (signal.aborted) return reject(signal.reason);
      if (this.pending.length >= this.capacity)
        return reject(new Error(msg("common.mediaDetailQueueIsFull")));
      const abort = () => {
        this.pending = this.pending.filter((entry) => entry !== start);
        reject(signal.reason);
      };
      const start = () => {
        signal.removeEventListener("abort", abort);
        this.active++;
        Promise.resolve()
          .then(work)
          .then(resolve, reject)
          .finally(() => {
            this.active--;
            this.drain();
          });
      };
      signal.addEventListener("abort", abort, { once: true });
      this.pending.push(start);
      this.drain();
    });
  }

  private drain() {
    while (this.active < this.concurrency && this.pending.length) this.pending.shift()?.();
  }
}

export const mediaInfoRequests = new MediaInfoQueue();

export function mediaClock(seconds: number) {
  if (!Number.isFinite(seconds) || seconds < 0) return "—:—";
  const value = Math.floor(seconds);
  const minutes = Math.floor(value / 60);
  return `${minutes}:${String(value % 60).padStart(2, "0")}`;
}
