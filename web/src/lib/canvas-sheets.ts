import { msg } from "@/i18n";
import { api } from "./api";
import {
  bounds,
  CANVAS_CARD_HEADER_HEIGHT,
  CANVAS_LIMIT,
  type CanvasDocument,
  type CanvasItem,
  canvasFile,
  canvasObjectCount,
} from "./canvas";
import {
  type CanvasFileItem,
  canvasBoardItems,
  currentVersion,
  versionFile,
} from "./canvas-creative";
import { type Frame, frameMembers } from "./canvas-frames";
import type { CanvasStore } from "./canvas-store";

export function sheetSources(doc: CanvasDocument, selected: CanvasItem[]) {
  const frame = selected.length === 1 && selected[0].kind === "frame" ? selected[0] : null;
  const cards = frame
    ? frameMembers(frame, canvasBoardItems(doc))
    : [...selected].sort((a, b) => a.y - b.y || a.x - b.x);
  return cards.flatMap((item) => {
    const source =
      item.kind === "generation"
        ? versionFile(doc, currentVersion(doc, item))
        : item.kind === "file"
          ? item
          : null;
    return source?.file.mime.startsWith("image/") ? [source] : [];
  });
}
export function tileRect(width: number, height: number, cols: number, rows: number, index: number) {
  const col = index % cols,
    row = Math.floor(index / cols);
  const x = Math.floor((width * col) / cols),
    y = Math.floor((height * row) / rows);
  return {
    x,
    y,
    width: Math.floor((width * (col + 1)) / cols) - x,
    height: Math.floor((height * (row + 1)) / rows) - y,
  };
}
async function raster(store: CanvasStore, item: CanvasFileItem) {
  const blob = await api.fileContent(store.sessionId, item.file);
  const image = await createImageBitmap(blob);
  if (image.width * image.height > 32 * 1024 * 1024) {
    image.close();
    throw new Error(msg("canvas.useImagesUpTo32Megapixels"));
  }
  return image;
}
function surface(width: number, height: number) {
  const canvas = document.createElement("canvas");
  canvas.width = width;
  canvas.height = height;
  const context = canvas.getContext("2d");
  if (!context) throw new Error(msg("canvas.imageProcessingIsUnavailable"));
  return context;
}
async function save(
  store: CanvasStore,
  ctx: CanvasRenderingContext2D,
  name: string,
  x: number,
  y: number,
  width: number,
): Promise<CanvasFileItem> {
  const canvas = ctx.canvas;
  const blob = await new Promise<Blob>((resolve, reject) =>
    canvas.toBlob(
      (b) => (b ? resolve(b) : reject(new Error(msg("canvas.pngEncodingFailed")))),
      "image/png",
    ),
  );
  if (blob.size > 64 * 1024 * 1024) throw new Error(msg("canvas.thePNGExceeds64MiBUseASmaller"));
  const height = Math.max(
    120,
    Math.min(2400, CANVAS_CARD_HEADER_HEIGHT + (width * canvas.height) / canvas.width),
  );
  canvas.width = 0;
  const file = await api.uploadFile(store.sessionId, new File([blob], name, { type: "image/png" }));
  return {
    kind: "file",
    id: crypto.randomUUID(),
    pinned: true,
    file: canvasFile(file),
    x,
    y,
    width,
    height,
  };
}
export async function createSheet(
  store: CanvasStore,
  sources: CanvasFileItem[],
  columns: number,
  rows: number,
  resolution: number,
  ratio: number,
  numbered: boolean,
) {
  const original = store.getSnapshot();
  const split = resolution === 0;
  const count = split ? columns * rows + 1 : 1;
  if (
    original.role !== "owner" ||
    !sources.length ||
    !Number.isInteger(columns) ||
    columns < 1 ||
    columns > 6 ||
    !Number.isInteger(rows) ||
    rows < 1 ||
    rows > 6 ||
    (!split && (![2048, 4096].includes(resolution) || sources.length > columns * rows)) ||
    (split && (sources.length !== 1 || count < 3))
  )
    throw new Error(msg("canvas.chooseAValidGridOfUpTo36"));
  if (canvasObjectCount(original.document.items) + count > CANVAS_LIMIT)
    throw new Error(msg("canvas.notEnoughSpaceOnTheCanvas"));
  const area = bounds(canvasBoardItems(original.document));
  const x = area ? area.x + area.width + 64 : 0,
    y = area?.y ?? 0;
  if (x > 97600 || y > 97600) throw new Error(msg("canvas.moveTheBoardAwayFromTheCanvasEdge"));
  const added: CanvasItem[] = [];
  const name = crypto.randomUUID().slice(0, 8);
  if (split) {
    const image = await raster(store, sources[0]);
    try {
      if (image.width < columns || image.height < rows)
        throw new Error(msg("canvas.theSourceIsSmallerThanThisGrid"));
      const width = Math.min(
        280,
        Math.floor((2352 - 24 * (columns - 1)) / columns),
        Math.floor(
          ((2352 / rows - 24 - CANVAS_CARD_HEADER_HEIGHT) * image.width * rows) /
            (image.height * columns),
        ),
      );
      if (width < 160) throw new Error(msg("canvas.theseTallTilesWillNotFitOneFrame"));
      const cell = Math.max(
        120,
        Math.ceil((width * Math.ceil(image.height / rows)) / Math.floor(image.width / columns)) +
          CANVAS_CARD_HEADER_HEIGHT,
      );
      if (48 + rows * (cell + 24) > 2400) throw new Error(msg("canvas.tilesExceedTheFrameHeight"));
      const frame: Frame = {
        kind: "frame",
        id: crypto.randomUUID(),
        title: msg("common.storyboard"),
        arrangement: "storyboard",
        columns,
        x,
        y,
        width: 24 + columns * (width + 24),
        height: 48 + rows * (cell + 24),
      };
      added.push(frame);
      for (let i = 0; i < rows * columns; i++) {
        const tile = tileRect(image.width, image.height, columns, rows, i);
        const ctx = surface(tile.width, tile.height);
        ctx.drawImage(
          image,
          tile.x,
          tile.y,
          tile.width,
          tile.height,
          0,
          0,
          tile.width,
          tile.height,
        );
        const card = await save(
          store,
          ctx,
          `tile-${name}-${String(i + 1).padStart(2, "0")}.png`,
          x + 24 + (i % columns) * (width + 24),
          y + 48 + Math.floor(i / columns) * (cell + 24),
          width,
        );
        added.push({ ...card, group: frame.id });
      }
    } finally {
      image.close();
    }
  } else {
    const aspect = (columns * ratio) / rows;
    const ctx = surface(
      Math.round(resolution * Math.min(1, aspect)),
      Math.round(resolution / Math.max(1, aspect)),
    );
    ctx.fillStyle = "#121416";
    ctx.fillRect(0, 0, ctx.canvas.width, ctx.canvas.height);
    for (const [index, item] of sources.entries()) {
      const image = await raster(store, item);
      try {
        const tile = tileRect(ctx.canvas.width, ctx.canvas.height, columns, rows, index);
        const scale = Math.min(tile.width / image.width, tile.height / image.height);
        const w = image.width * scale,
          h = image.height * scale;
        ctx.drawImage(image, tile.x + (tile.width - w) / 2, tile.y + (tile.height - h) / 2, w, h);
        if (numbered) {
          const font = Math.max(12, Math.round(Math.min(tile.width, tile.height) * 0.075));
          ctx.fillStyle = "#000b";
          ctx.fillRect(tile.x + font / 2, tile.y + font / 2, font * 2.2, font * 1.6);
          ctx.fillStyle = "white";
          ctx.font = `600 ${font}px monospace`;
          ctx.fillText(String(index + 1).padStart(2, "0"), tile.x + font, tile.y + font * 1.65);
        }
      } finally {
        image.close();
      }
    }
    added.push(await save(store, ctx, `storyboard-${name}.png`, x, y, 360));
  }
  const latest = store.getSnapshot();
  if (latest.role !== "owner" || latest.document !== original.document)
    throw new Error(msg("canvas.boardChangedFindTheSavedImagesInSession"));
  store.edit([...latest.document.items, ...added]);
  if (store.getSnapshot().error)
    throw new Error(store.getSnapshot().error ?? msg("canvas.couldNotAddImages"));
  return added[0].id;
}
