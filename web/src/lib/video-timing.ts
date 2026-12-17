// Keep the slider in whole frames to avoid drift on fractional-rate video.
// Without a rate the scale is milliseconds and no frame numbers are inferred.
export function videoScale(duration: number, fps?: number) {
  const rate = fps && Number.isFinite(fps) && fps > 0 ? fps : undefined;
  const units = rate ?? 1000;
  const count = Math.max(1, Math.round(duration * units));
  const last = Math.min(count - 1, Math.floor(86400 * units));
  const tick = (seconds: number) => Math.max(0, Math.round(seconds * units));
  // FFmpeg seeks to the first frame at or after the timestamp. Do not
  // round a fractional frame boundary up to the next microsecond.
  const time = (index: number) =>
    index >= count ? duration : Math.floor((index * 1e6) / units) / 1e6;
  return { rate, units, count, last, tick, time };
}

export const canvasClipLimits = { min: 1, max: 360, end: 86400 + 360 };
export const uploadClipLimits = { min: 0.05, max: 86400, end: 86400 };

export function clipTimes(
  start: number,
  end: number,
  duration: number,
  movingEnd: boolean,
  limits = canvasClipLimits,
) {
  const limit = Math.min(duration, limits.end);
  const minimum = Math.min(limits.min, duration);
  if (movingEnd) {
    start = Math.max(0, Math.min(start, limit - minimum, 86400));
    end = Math.max(start + minimum, Math.min(end, start + limits.max, limit));
  } else {
    end = Math.max(minimum, Math.min(end, limit));
    start = Math.max(0, end - limits.max, Math.min(start, end - minimum, 86400));
  }
  return { start_time: start, duration: Number((end - start).toFixed(6)) };
}
