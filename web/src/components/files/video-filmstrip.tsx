import { useEffect, useRef } from "react";

// A single short-lived decoder samples the strip in order, independently of
// playback. The strip is decorative, so a failed seek never blocks editing.
export function VideoFilmstrip({
  src,
  duration,
  onRate,
}: {
  src: string;
  duration: number;
  onRate?: (rate: number) => void;
}) {
  const strip = useRef<HTMLCanvasElement>(null);
  useEffect(() => {
    const canvas = strip.current;
    const context = canvas?.getContext("2d");
    if (!canvas || !context || !duration) return;
    const count = Math.max(4, Math.min(12, Math.ceil(canvas.clientWidth / 64)));
    const width = 128;
    const height = 80;
    canvas.width = count * width;
    canvas.height = height;
    const sampler = document.createElement("video");
    sampler.muted = true;
    sampler.playsInline = true;
    sampler.preload = "metadata";
    let index = 0;
    let callback: number | undefined;
    let probeTimeout: number | undefined;
    function stopProbe() {
      window.clearTimeout(probeTimeout);
      if (callback !== undefined) sampler.cancelVideoFrameCallback(callback);
      callback = undefined;
      sampler.pause();
    }
    const timeout = window.setTimeout(dispose, 12000);
    function dispose() {
      window.clearTimeout(timeout);
      stopProbe();
      sampler.onloadedmetadata = sampler.onseeked = sampler.onerror = null;
      if (sampler.hasAttribute("src")) {
        sampler.removeAttribute("src");
        sampler.load();
      }
    }
    function seek() {
      sampler.currentTime = ((index + 0.5) / count) * duration;
    }
    // Local files have no server metadata. Sample consecutive presentation
    // timestamps on the muted thumbnail decoder, never the visible player.
    sampler.onloadedmetadata = () => {
      if (!onRate || !sampler.requestVideoFrameCallback) {
        seek();
        return;
      }
      function finish() {
        if (callback === undefined) return;
        stopProbe();
        seek();
      }
      let first: VideoFrameCallbackMetadata | undefined;
      const measure: VideoFrameRequestCallback = (_, frame) => {
        first ??= frame;
        const elapsed = frame.mediaTime - first.mediaTime;
        const count = frame.presentedFrames - first.presentedFrames;
        if (count >= 4 && elapsed > 0) {
          const fps = count / elapsed;
          if (fps > 0 && fps <= 240) onRate(fps);
          finish();
        } else callback = sampler.requestVideoFrameCallback(measure);
      };
      sampler.playbackRate = 0.5;
      callback = sampler.requestVideoFrameCallback(measure);
      // Four half-speed frames can take over a second on low-rate clips.
      probeTimeout = window.setTimeout(finish, 2000);
      void sampler.play().catch(finish);
    };
    sampler.onerror = dispose;
    sampler.onseeked = () => {
      const scale = Math.max(width / sampler.videoWidth, height / sampler.videoHeight);
      const sw = width / scale;
      const sh = height / scale;
      context.drawImage(
        sampler,
        (sampler.videoWidth - sw) / 2,
        (sampler.videoHeight - sh) / 2,
        sw,
        sh,
        index * width,
        0,
        width,
        height,
      );
      if (++index < count) seek();
      else dispose();
    };
    sampler.src = src;
    return dispose;
  }, [src, duration, onRate]);
  return <canvas ref={strip} aria-hidden className="absolute inset-0 size-full rounded-md" />;
}
