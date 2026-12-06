import { afterEach, describe, expect, it, vi } from "vitest";
import {
  captureImage,
  captureName,
  cropPixels,
  fullCrop,
  mediaKind,
  moveVideoRange,
  normalizedCrop,
} from "./media-selection";

afterEach(() => vi.restoreAllMocks());

describe("media selections", () => {
  it("bounds video ranges and preserves their length when moving the selection", () => {
    expect(moveVideoRange({ start: 2, end: 8 }, 10, "move", 5)).toEqual({ start: 4, end: 10 });
    expect(moveVideoRange({ start: 2, end: 8 }, 10, "move", -5)).toEqual({ start: 0, end: 6 });
    expect(moveVideoRange({ start: 2, end: 8 }, 10, "start", 10)).toEqual({ start: 7.95, end: 8 });
    expect(moveVideoRange({ start: 2, end: 8 }, 10, "end", -10)).toEqual({ start: 2, end: 2.05 });
  });
  it("preserves Unicode names while leaving byte space for capture timestamps", () => {
    const name = captureName(`${"报告😀".repeat(60)}.mp4`, "frame-12345.123s-16");
    expect(new TextEncoder().encode(name).length).toBeLessThan(240);
    expect(name).toMatch(/-frame-12345.123s-16.png$/);
    expect(name).not.toContain("\ufffd");
  });
  it("handles reverse drags, bounds and native-pixel cropping", () => {
    const crop = normalizedCrop({ x: 90, y: 80 }, { x: 10, y: -30 });
    expect(crop).toEqual({ x: 10, y: 0, width: 80, height: 80 });
    expect(cropPixels(crop, 2000, 1000)).toEqual({ x: 200, y: 0, width: 1600, height: 800 });
    expect(cropPixels({ x: 100, y: 100, width: 50, height: 50 }, 7, 5)).toEqual({
      x: 6,
      y: 4,
      width: 1,
      height: 1,
    });
  });

  it("exports only selected pixels, limiting large canvas allocations", async () => {
    const image = document.createElement("img");
    Object.defineProperties(image, {
      naturalWidth: { value: 16000 },
      naturalHeight: { value: 8000 },
    });
    const draw = vi.fn();
    let output: HTMLCanvasElement | undefined;
    vi.spyOn(HTMLCanvasElement.prototype, "getContext").mockImplementation(function (
      this: HTMLCanvasElement,
    ) {
      output = this;
      return { drawImage: draw } as unknown as CanvasRenderingContext2D;
    });
    vi.spyOn(HTMLCanvasElement.prototype, "toBlob").mockImplementation((callback) =>
      callback(new Blob(["pixels"], { type: "image/png" })),
    );
    const file = await captureImage(image, { x: 25, y: 50, width: 50, height: 25 }, "crop.png");
    expect(draw).toHaveBeenCalledWith(image, 4000, 4000, 8000, 2000, 0, 0, 4096, 1024);
    expect(output?.width).toBe(4096);
    expect(file.name).toBe("crop.png");
    expect(file.type).toBe("image/png");
  });

  it("uses native video dimensions for frame captures and reports decoding failures", async () => {
    const video = document.createElement("video");
    await expect(captureImage(video, fullCrop, "frame.png")).rejects.toThrow("load");
    Object.defineProperties(video, { videoWidth: { value: 1920 }, videoHeight: { value: 1080 } });
    const draw = vi.fn();
    vi.spyOn(HTMLCanvasElement.prototype, "getContext").mockReturnValue({
      drawImage: draw,
    } as unknown as CanvasRenderingContext2D);
    vi.spyOn(HTMLCanvasElement.prototype, "toBlob").mockImplementation((callback) =>
      callback(null),
    );
    await expect(captureImage(video, fullCrop, "frame.png")).rejects.toThrow("capture");
    expect(draw).toHaveBeenCalledWith(video, 0, 0, 1920, 1080, 0, 0, 1920, 1080);
  });

  it("recognizes media even when the browser supplies no MIME type", () => {
    expect(mediaKind(new File([], "photo.JPG"))).toBe("image");
    expect(mediaKind(new File([], "clip.MOV"))).toBe("video");
    expect(mediaKind(new File([], "report.pdf", { type: "application/pdf" }))).toBe("file");
  });
});
