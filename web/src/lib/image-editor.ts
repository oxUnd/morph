import { msg } from "@/i18n";
import type { Crop } from "./media-selection";

export type ImagePoint = { x: number; y: number };
export type ImageSize = { width: number; height: number };
export type ImagePadding = { left: number; top: number; right: number; bottom: number };
export type BrushStroke = { id: string; points: ImagePoint[]; size: number; erase: boolean };
export type ImageAnnotation = { id: string; region: Crop; label: string };
export type ImageSelection = {
  region: Crop | null;
  strokes: BrushStroke[];
  padding: ImagePadding;
  annotations: ImageAnnotation[];
  activeAnnotation?: string;
};
export const initialImageSelection: ImageSelection = {
  region: null,
  strokes: [],
  annotations: [],
  padding: { left: 25, top: 25, right: 25, bottom: 25 },
};
export const imageRatios = [
  {
    value: "free",
    get label() {
      return msg("common.free");
    },
  },
  {
    value: "1:1",
    get label() {
      return msg("common.square11");
    },
  },
  {
    value: "4:5",
    get label() {
      return msg("common.portrait45");
    },
  },
  {
    value: "3:2",
    get label() {
      return msg("common.photo32");
    },
  },
  {
    value: "16:9",
    get label() {
      return msg("common.landscape169");
    },
  },
  {
    value: "9:16",
    get label() {
      return msg("common.vertical916");
    },
  },
];
const clamp = (value: number, min: number, max: number) => Math.max(min, Math.min(max, value));

export function ratioCrop(size: ImageSize, value: string): Crop {
  if (value === "free") return { x: 0, y: 0, width: 100, height: 100 };
  const [wide, high] = value.split(":").map(Number);
  const factor = (wide / high) * (size.height / size.width);
  const width = Math.min(100, 100 * factor);
  const height = Math.min(100, 100 / factor);
  return { x: (100 - width) / 2, y: (100 - height) / 2, width, height };
}

export function moveImageRegion(region: Crop, delta: ImagePoint): Crop {
  return {
    ...region,
    x: clamp(region.x + delta.x, 0, 100 - region.width),
    y: clamp(region.y + delta.y, 0, 100 - region.height),
  };
}

export function resizeImageRegion(
  region: Crop,
  corner: string,
  point: ImagePoint,
  ratio = "free",
  size: ImageSize = { width: 1, height: 1 },
): Crop {
  const anchor = {
    x: corner.includes("w") ? region.x + region.width : region.x,
    y: corner.includes("n") ? region.y + region.height : region.y,
  };
  const west = corner.includes("w"),
    north = corner.includes("n");
  let width = clamp(Math.abs(point.x - anchor.x), 0.1, west ? anchor.x : 100 - anchor.x);
  let height = clamp(Math.abs(point.y - anchor.y), 0.1, north ? anchor.y : 100 - anchor.y);
  if (ratio !== "free") {
    const [wide, high] = ratio.split(":").map(Number);
    const factor = (wide / high) * (size.height / size.width);
    height = width / factor;
    const maximum = north ? anchor.y : 100 - anchor.y;
    if (height > maximum) {
      height = maximum;
      width = height * factor;
    }
  }
  return {
    x: west ? anchor.x - width : anchor.x,
    y: north ? anchor.y - height : anchor.y,
    width,
    height,
  };
}

export function expansionSize(size: ImageSize, padding: ImagePadding) {
  const x = Math.round((size.width * padding.left) / 100),
    y = Math.round((size.height * padding.top) / 100);
  return {
    x,
    y,
    width: size.width + x + Math.round((size.width * padding.right) / 100),
    height: size.height + y + Math.round((size.height * padding.bottom) / 100),
  };
}

export function expansionRatio(size: ImageSize, value: string): ImagePadding {
  const cropped = ratioCrop(size, value);
  if (cropped.width < 100) {
    const extra = (100 / cropped.width - 1) * 50;
    return { left: 0, right: 0, top: extra, bottom: extra };
  }
  const extra = (100 / cropped.height - 1) * 50;
  return { left: extra, right: extra, top: 0, bottom: 0 };
}

/* Source mask: opaque pixels are protected, transparent pixels are editable. */
export function paintImageMask(
  context: CanvasRenderingContext2D,
  size: ImageSize,
  strokes: BrushStroke[],
  preview = false,
) {
  context.clearRect(0, 0, size.width, size.height);
  if (!preview) {
    context.fillStyle = "white";
    context.fillRect(0, 0, size.width, size.height);
  }
  for (const stroke of strokes) {
    context.globalCompositeOperation = preview
      ? stroke.erase
        ? "destination-out"
        : "source-over"
      : stroke.erase
        ? "source-over"
        : "destination-out";
    context.strokeStyle = context.fillStyle = preview ? "#18a999" : "white";
    context.lineWidth = Math.max(1, (size.width * stroke.size) / 100);
    context.lineCap = context.lineJoin = "round";
    const first = stroke.points[0];
    if (!first) continue;
    context.beginPath();
    context.arc(
      (first.x * size.width) / 100,
      (first.y * size.height) / 100,
      context.lineWidth / 2,
      0,
      Math.PI * 2,
    );
    context.fill();
    context.beginPath();
    context.moveTo((first.x * size.width) / 100, (first.y * size.height) / 100);
    for (const point of stroke.points.slice(1))
      context.lineTo((point.x * size.width) / 100, (point.y * size.height) / 100);
    context.stroke();
  }
  context.globalCompositeOperation = "source-over";
}

export function overlappingAnnotations(annotations: ImageAnnotation[]) {
  const pairs: string[] = [];
  for (let left = 0; left < annotations.length; left++)
    for (let right = left + 1; right < annotations.length; right++) {
      const a = annotations[left].region,
        b = annotations[right].region;
      if (
        Math.min(a.x + a.width, b.x + b.width) > Math.max(a.x, b.x) &&
        Math.min(a.y + a.height, b.y + b.height) > Math.max(a.y, b.y)
      )
        pairs.push(`${left + 1} / ${right + 1}`);
    }
  return pairs;
}
