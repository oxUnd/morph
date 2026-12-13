import { describe, expect, it, vi } from "vitest";
import {
  audioFormat,
  MediaInfoQueue,
  mediaAspectRatio,
  mediaAudioCodec,
  mediaBitRate,
  mediaChannels,
  mediaDuration,
  mediaFrameRate,
  mediaSampleRate,
} from "./media-info";

describe("actual media specifications", () => {
  it("reduces pixel ratios and preserves display pixel aspect and fractional rates", () => {
    expect(mediaAspectRatio({ width: 1776, height: 2368 })).toBe("3:4");
    expect(mediaAspectRatio({ width: 720, height: 1280 })).toBe("9:16");
    expect(mediaAspectRatio({ width: 720, height: 576, aspect_width: 16, aspect_height: 9 })).toBe(
      "16:9",
    );
    expect(mediaFrameRate(30000 / 1001)).toBe("29.97 fps");
    expect(mediaFrameRate(24)).toBe("24 fps");
    expect(mediaFrameRate(undefined)).toBe("");
    expect(mediaFrameRate(0)).toBe("");
    expect(mediaFrameRate(NaN)).toBe("");
    expect(mediaDuration(14.96)).toBe("14.96 s");
    expect(mediaAspectRatio({ width: 0, height: 0 })).toBe("");
  });

  it("limits probes to two requests and cancels queued work before issuing network requests", async () => {
    const queue = new MediaInfoQueue();
    const signal = new AbortController().signal;
    let finish = (_value: string) => {};
    const held = () =>
      new Promise<string>((resolve) => {
        finish = resolve;
      });
    const first = queue.run(held, signal);
    const second = queue.run(() => Promise.resolve("second"), signal);
    const controller = new AbortController();
    const work = vi.fn(() => Promise.resolve("cancelled"));
    const queued = queue.run(work, controller.signal);
    const rejected = expect(queued).rejects.toMatchObject({ name: "AbortError" });
    controller.abort();
    await rejected;
    expect(work).not.toHaveBeenCalled();
    expect(await second).toBe("second");
    finish("first");
    expect(await first).toBe("first");
    expect(await queue.run(() => Promise.resolve("after"), signal)).toBe("after");
  });
});

it("formats real audio specifications without inventing missing values or image ratios", () => {
  expect(mediaAspectRatio({ duration_seconds: 12, audio_channels: 2 })).toBe("");
  expect(audioFormat("audio/mpeg")).toBe("MP3");
  expect(mediaAudioCodec("pcm_s16le")).toBe("PCM");
  expect(mediaSampleRate(44100)).toBe("44.1 kHz");
  expect(mediaChannels(1)).toBe("Mono");
  expect(mediaChannels(2)).toBe("Stereo");
  expect(mediaChannels(6)).toBe("6 channels");
  expect(mediaChannels(2.5)).toBe("");
  expect(mediaBitRate(128000)).toBe("128 kbps");
  expect(mediaSampleRate(undefined)).toBe("");
  expect(mediaSampleRate(NaN)).toBe("");
  expect(mediaBitRate(Infinity)).toBe("");
});
