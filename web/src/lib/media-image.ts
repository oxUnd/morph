import { msg } from "@/i18n";
export interface MediaImageRequest {
  kind: "heif" | "audio" | "video";
  url: string;
  mime: string;
  bytes: number;
  size: number;
  headers: Record<string, string>;
}

function videoFrame(url: string, signal: AbortSignal): Promise<Blob | null> {
  return new Promise((resolve, reject) => {
    if (signal.aborted) {
      reject(signal.reason);
      return;
    }
    const video = document.createElement("video");
    const cleanup = () => {
      video.onloadedmetadata = video.onseeked = video.onloadeddata = video.onerror = null;
      signal.removeEventListener("abort", abort);
      video.pause();
      video.removeAttribute("src");
      video.load();
    };
    const abort = () => {
      cleanup();
      reject(signal.reason);
    };
    signal.addEventListener("abort", abort, { once: true });
    let captured = false;
    const capture = () => {
      if (captured || video.readyState < 2 || !video.videoWidth || !video.videoHeight) return;
      captured = true;
      const scale = Math.min(1, 256 / Math.max(video.videoWidth, video.videoHeight));
      const canvas = document.createElement("canvas");
      canvas.width = Math.max(1, Math.round(video.videoWidth * scale));
      canvas.height = Math.max(1, Math.round(video.videoHeight * scale));
      try {
        canvas.getContext("2d")?.drawImage(video, 0, 0, canvas.width, canvas.height);
        canvas.toBlob(
          (blob) => {
            cleanup();
            resolve(blob);
          },
          "image/jpeg",
          0.8,
        );
      } catch {
        cleanup();
        resolve(null);
      }
    };
    video.preload = "auto";
    video.muted = true;
    video.playsInline = true;
    video.onloadedmetadata = () => {
      const time = Math.min(0.1, Number.isFinite(video.duration) ? video.duration / 2 : 0);
      if (time > 0) video.currentTime = time;
      else capture();
    };
    video.onseeked = capture;
    video.onloadeddata = () => {
      if (video.currentTime === 0) capture();
    };
    video.onerror = () => {
      cleanup();
      resolve(null);
    };
    video.src = url;
  });
}

interface Job {
  request: MediaImageRequest;
  start: () => void;
}

export class MediaImageQueue {
  private pending: Job[] = [];
  private active = 0;
  private heifActive = false;

  constructor(
    private createWorker: () => Worker = () =>
      new Worker(new URL("./media-image.worker.ts", import.meta.url), { type: "module" }),
  ) {}

  decode(request: MediaImageRequest, signal: AbortSignal): Promise<Blob | null> {
    return new Promise((resolve, reject) => {
      if (signal.aborted) {
        reject(signal.reason);
        return;
      }
      if (this.pending.length >= 64) {
        reject(new Error(msg("common.mediaPreviewQueueIsFull")));
        return;
      }
      const cancellation = new AbortController();
      let worker: Worker | undefined;
      let started = false;
      let finished = false;
      const finish = (blob: Blob | null, error?: unknown) => {
        if (finished) return;
        finished = true;
        clearTimeout(timer);
        signal.removeEventListener("abort", abort);
        cancellation.abort();
        worker?.terminate();
        this.pending = this.pending.filter((entry) => entry !== job);
        if (started) {
          this.active--;
          if (request.kind === "heif") this.heifActive = false;
        }
        if (error) reject(error);
        else resolve(blob);
        this.drain();
      };
      const abort = () =>
        finish(
          null,
          signal.reason ?? new DOMException(msg("common.previewCancelled"), "AbortError"),
        );
      const timer = setTimeout(
        () => finish(null, new Error(msg("common.mediaPreviewTimedOut"))),
        30_000,
      );
      const job: Job = {
        request,
        start: () => {
          started = true;
          this.active++;
          if (request.kind === "heif") this.heifActive = true;
          try {
            worker = this.createWorker();
            worker.onerror = () =>
              finish(null, new Error(msg("common.couldNotLoadTheMediaPreviewWorker")));
            worker.onmessage = async (
              event: MessageEvent<{ blob?: Blob | null; error?: string }>,
            ) => {
              worker?.terminate();
              const { blob, error } = event.data;
              if (request.kind === "video" && !blob) {
                try {
                  finish(await videoFrame(request.url, cancellation.signal));
                } catch (failure) {
                  finish(null, failure);
                }
              } else finish(blob ?? null, error ? new Error(error) : undefined);
            };
            worker.postMessage(request);
          } catch (error) {
            finish(null, error);
          }
        },
      };
      signal.addEventListener("abort", abort, { once: true });
      this.pending.push(job);
      this.drain();
    });
  }

  private drain() {
    while (this.active < 2) {
      const index = this.pending.findIndex(
        (job) => job.request.kind !== "heif" || !this.heifActive,
      );
      if (index < 0) return;
      const job = this.pending.splice(index, 1)[0];
      job?.start();
    }
  }
}

export const mediaImages = new MediaImageQueue();
