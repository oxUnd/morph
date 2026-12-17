import { expect, it } from "vitest";
import { clipTimes, uploadClipLimits, videoScale } from "./video-timing";

it.each([24, 25, 30, 60, 30000 / 1001, 24000 / 1001])(
  "steps in source frames without rounding past the last frame at %f fps",
  (fps) => {
    const scale = videoScale(3000 / fps, fps);
    expect(scale.last).toBe(2999);
    for (const index of [0, 1, 60, 2999]) {
      expect(scale.tick(scale.time(index))).toBe(index);
      expect(scale.time(index)).toBeCloseTo(index / fps, 5);
    }
    expect(scale.time(scale.last)).toBeLessThan(3000 / fps);
    expect(scale.time(scale.count)).toBe(3000 / fps);
  },
);

it("falls back to milliseconds instead of assuming a frame rate", () => {
  const scale = videoScale(2);
  expect(scale.rate).toBeUndefined();
  expect(scale.time(scale.last)).toBe(1.999);
  expect(scale.tick(1.234)).toBe(1234);
});

it("bounds the active clip endpoint against the source, minimum and maximum length", () => {
  expect(clipTimes(2, 4.48, 8, true)).toEqual({ start_time: 2, duration: 2.48 });
  expect(clipTimes(2, 5, 3.12, true)).toEqual({ start_time: 2, duration: 1.12 });
  expect(clipTimes(0, 4, 8, false)).toEqual({ start_time: 0, duration: 4 });
  expect(clipTimes(3.9, 4, 8, false)).toEqual({ start_time: 3, duration: 1 });
  expect(clipTimes(1, 1.1, 8, true)).toEqual({ start_time: 1, duration: 1 });
  expect(clipTimes(2, 500, 900, true)).toEqual({ start_time: 2, duration: 360 });
  expect(clipTimes(2, 500, 900, false)).toEqual({ start_time: 140, duration: 360 });
});

it("allows short upload clips and caps their endpoint at 24 hours", () => {
  expect(clipTimes(1.2, 1.6, 8, true, uploadClipLimits)).toEqual({
    start_time: 1.2,
    duration: 0.4,
  });
  expect(clipTimes(1, 1.01, 8, true, uploadClipLimits).duration).toBe(0.05);
  expect(clipTimes(86399, 90000, 90000, true, uploadClipLimits)).toEqual({
    start_time: 86399,
    duration: 1,
  });
});
