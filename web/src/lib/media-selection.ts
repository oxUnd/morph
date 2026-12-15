import { msg } from "@/i18n";
export interface Crop {
  x: number;
  y: number;
  width: number;
  height: number;
}

export const fullCrop: Crop = { x: 0, y: 0, width: 100, height: 100 };

export interface VideoRange {
  start: number;
  end: number;
}

export interface VideoClip extends VideoRange {
  crop: Crop;
}

export function moveVideoRange(
  value: VideoRange,
  duration: number,
  mode: "start" | "end" | "move",
  delta: number,
): VideoRange {
  const minimum = Math.min(0.05, duration);
  if (mode === "start")
    return {
      start: Math.max(0, Math.min(value.end - minimum, value.start + delta)),
      end: value.end,
    };
  if (mode === "end")
    return {
      start: value.start,
      end: Math.max(value.start + minimum, Math.min(duration, value.end + delta)),
    };
  const offset = Math.max(-value.start, Math.min(duration - value.end, delta));
  return { start: value.start + offset, end: value.end + offset };
}

export function captureName(original: string, suffix: string, extension = "png"): string {
  const encoder = new TextEncoder();
  let base = "";
  let bytes = 0;
  for (const character of original.replace(/\.[^.]*$/, "")) {
    bytes += encoder.encode(character).length;
    if (bytes > 160) break;
    base += character;
  }
  return `${base || "capture"}-${suffix}.${extension}`;
}

export function normalizedCrop(
  start: { x: number; y: number },
  end: { x: number; y: number },
): Crop {
  const clamp = (value: number) => Math.max(0, Math.min(100, value));
  const left = clamp(Math.min(start.x, end.x));
  const top = clamp(Math.min(start.y, end.y));
  return {
    x: left,
    y: top,
    width: clamp(Math.max(start.x, end.x)) - left,
    height: clamp(Math.max(start.y, end.y)) - top,
  };
}

export function cropPixels(crop: Crop, width: number, height: number) {
  const x = Math.min(width - 1, Math.max(0, Math.floor((crop.x * width) / 100)));
  const y = Math.min(height - 1, Math.max(0, Math.floor((crop.y * height) / 100)));
  return {
    x,
    y,
    width: Math.max(1, Math.min(width - x, Math.round((crop.width * width) / 100))),
    height: Math.max(1, Math.min(height - y, Math.round((crop.height * height) / 100))),
  };
}

export async function captureImage(
  source: HTMLImageElement | HTMLVideoElement,
  crop: Crop,
  name: string,
): Promise<File> {
  const width = source instanceof HTMLVideoElement ? source.videoWidth : source.naturalWidth;
  const height = source instanceof HTMLVideoElement ? source.videoHeight : source.naturalHeight;
  if (!width || !height) throw new Error(msg("common.waitForTheMediaToLoadBeforeCapturing"));
  const region = cropPixels(crop, width, height);
  const scale = Math.min(1, 4096 / Math.max(region.width, region.height));
  const canvas = document.createElement("canvas");
  canvas.width = Math.max(1, Math.round(region.width * scale));
  canvas.height = Math.max(1, Math.round(region.height * scale));
  const context = canvas.getContext("2d");
  if (!context) throw new Error(msg("common.imageCaptureIsUnavailableInThisBrowser"));
  context.drawImage(
    source,
    region.x,
    region.y,
    region.width,
    region.height,
    0,
    0,
    canvas.width,
    canvas.height,
  );
  const blob = await new Promise<Blob>((resolve, reject) =>
    canvas.toBlob(
      (value) =>
        value ? resolve(value) : reject(new Error(msg("common.couldNotCaptureThisImage"))),
      "image/png",
    ),
  );
  return new File([blob], name, { type: "image/png" });
}

export function mediaKind(file: File): "image" | "video" | "file" {
  if (file.type.startsWith("image/") || /\.(png|jpe?g|gif|webp|avif|bmp|svg)$/i.test(file.name))
    return "image";
  if (file.type.startsWith("video/") || /\.(mp4|webm|mov|m4v|ogv)$/i.test(file.name))
    return "video";
  return "file";
}
