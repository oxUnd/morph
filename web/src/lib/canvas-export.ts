import { msg } from "@/i18n";
import {
  bounds,
  CANVAS_CARD_HEADER_HEIGHT,
  CANVAS_CARD_TITLE_SIZE,
  type CanvasDocument,
  type CanvasItem,
  type Rect,
} from "./canvas";
import {
  canvasBoardItems,
  canvasLayoutConnections,
  currentVersion,
  versionFile,
} from "./canvas-creative";

export type CanvasExportFormat = "json" | "png" | "svg" | "pdf" | "zip";
export interface CanvasExportOptions {
  scale?: number;
  scope?: "board" | "selection" | "frames";
  selected?: string[];
  layout?: CanvasItem[];
}

export function downloadCanvas(blob: Blob, name: string) {
  const url = URL.createObjectURL(blob);
  const link = document.createElement("a");
  link.href = url;
  link.download = name;
  link.click();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}

const escapeXml = (value: string) =>
  value.replace(
    /[<>&"']/g,
    (character) =>
      ({ "<": "&lt;", ">": "&gt;", "&": "&amp;", '"': "&quot;", "'": "&apos;" })[
        character
      ] as string,
  );

export function canvasExportItems(document: CanvasDocument, options: CanvasExportOptions = {}) {
  const measured = new Map(options.layout?.map((item) => [item.id, item]));
  const items = canvasBoardItems(document).map((item) => measured.get(item.id) ?? item);
  if (options.scope !== "selection") return items;
  const included = new Set(options.selected);
  for (let pass = 0; pass < items.length; pass++) {
    let changed = false;
    for (const item of items)
      if (item.group && included.has(item.group) && !included.has(item.id)) {
        included.add(item.id);
        changed = true;
      }
    if (!changed) break;
  }
  const chosen = items.filter((item) => included.has(item.id));
  if (!chosen.length) throw new Error(msg("canvas.selectAtLeastOneCanvasItemToExport"));
  return chosen;
}

function svgText(value: string, x: number, y: number, width: number, height: number, size = 14) {
  const lines: string[] = [];
  const context = window.document.createElement("canvas").getContext("2d");
  if (context) context.font = `${size}px sans-serif`;
  const lineHeight = size * 1.4;
  let line = "";
  for (const character of value) {
    const length = context
      ? context.measureText(line + character).width
      : (line.length + 1) * size * 0.6;
    if (character === "\n" || length > width) {
      lines.push(line);
      line = "";
      if (lines.length * lineHeight >= height) break;
    }
    if (character !== "\n") line += character;
  }
  if (line && lines.length * lineHeight < height) lines.push(line);
  return `<text font-family="sans-serif" font-size="${size}" fill="#263b35">${lines.map((text, index) => `<tspan x="${x}" y="${y + size + index * lineHeight}">${escapeXml(text)}</tspan>`).join("")}</text>`;
}

async function dataUrl(blob: Blob): Promise<string> {
  return new Promise((resolve, reject) => {
    const reader = new FileReader();
    reader.onload = () => resolve(String(reader.result));
    reader.onerror = () => reject(new Error(msg("canvas.couldNotReadExportMedia")));
    reader.readAsDataURL(blob);
  });
}

async function svgPage(
  document: CanvasDocument,
  items: CanvasItem[],
  load: (id: string) => Promise<Blob>,
  area?: Rect,
): Promise<{ blob: Blob; rect: Rect }> {
  const content = area ?? bounds(items) ?? { x: 0, y: 0, width: 640, height: 360 };
  const rect = {
    x: content.x - 32,
    y: content.y - 32,
    width: content.width + 64,
    height: content.height + 64,
  };
  const fragments: string[] = [];
  const card = async (item: CanvasItem) => {
    fragments.push(
      `<rect x="${item.x}" y="${item.y}" width="${item.width}" height="${item.height}" rx="4" fill="${item.kind === "frame" ? "#e6eeeb" : "white"}" stroke="#cbd5d1"/>`,
    );
    const title =
      item.title ||
      (item.kind === "file"
        ? item.file.name
        : item.kind === "generation"
          ? `${item.modality} · ${item.status ?? "idle"}`
          : msg("common.note"));
    const header = CANVAS_CARD_HEADER_HEIGHT;
    const size = CANVAS_CARD_TITLE_SIZE;
    fragments.push(
      svgText(title, item.x + 12, item.y + (header - size) / 2, item.width - 24, size, size),
    );
    const file =
      item.kind === "file"
        ? item
        : item.kind === "generation"
          ? versionFile(document, currentVersion(document, item))
          : undefined;
    if (file?.file.mime.startsWith("image/")) {
      const blob = await load(file.id);
      /* Rasterize SVG assets before embedding to keep scripted/external SVG content out of exports. */
      let safe = blob;
      if (file.file.mime === "image/svg+xml" || blob.type === "image/svg+xml") {
        const image = new Image();
        const url = URL.createObjectURL(blob);
        try {
          image.src = url;
          await image.decode();
          const raster = window.document.createElement("canvas");
          const factor = Math.min(1, 4096 / image.naturalWidth, 4096 / image.naturalHeight);
          raster.width = Math.max(1, Math.round(image.naturalWidth * factor));
          raster.height = Math.max(1, Math.round(image.naturalHeight * factor));
          const context = raster.getContext("2d");
          if (!context) throw new Error(msg("canvas.svgConversionUnavailable"));
          context.drawImage(image, 0, 0, raster.width, raster.height);
          safe = await canvasBlob(raster);
        } finally {
          URL.revokeObjectURL(url);
        }
      }
      fragments.push(
        `<image href="${await dataUrl(safe)}" x="${item.x + 8}" y="${item.y + header + 4}" width="${item.width - 16}" height="${Math.max(1, item.height - header - 12)}" preserveAspectRatio="xMidYMid meet"/>`,
      );
    } else if (item.kind !== "frame") {
      const value =
        item.kind === "note"
          ? item.text
          : item.kind === "generation"
            ? [item.prompt, item.output_text].filter(Boolean).join("\n\n")
            : `${item.file.mime}\n${item.file.name}`;
      fragments.push(
        svgText(
          value,
          item.x + 14,
          item.y + header + 6,
          item.width - 28,
          item.height - header - 20,
        ),
      );
    }
  };
  for (const frame of items.filter((item) => item.kind === "frame")) await card(frame);
  const arrows = new Set<string>();
  for (const edge of canvasLayoutConnections(document, items)) {
    fragments.push(`<path d="${edge.path}" fill="none" stroke="#24736a" stroke-width="2"/>`);
    if (edge.arrow) arrows.add(edge.arrow);
  }
  for (const arrow of arrows) fragments.push(`<polygon points="${arrow}" fill="#24736a"/>`);
  for (const item of items.filter((item) => item.kind !== "frame")) await card(item);
  return {
    blob: new Blob(
      [
        `<svg xmlns="http://www.w3.org/2000/svg" width="${rect.width}" height="${rect.height}" viewBox="${rect.x} ${rect.y} ${rect.width} ${rect.height}"><rect x="${rect.x}" y="${rect.y}" width="${rect.width}" height="${rect.height}" fill="#f7f8f6"/>${fragments.join("")}</svg>`,
      ],
      { type: "image/svg+xml" },
    ),
    rect,
  };
}

async function rasterPage(page: { blob: Blob; rect: Rect }, scale = 2): Promise<HTMLCanvasElement> {
  const factor = Math.min(
    Math.max(1, scale),
    8192 / page.rect.width,
    8192 / page.rect.height,
    Math.sqrt(32_000_000 / (page.rect.width * page.rect.height)),
  );
  const canvas = window.document.createElement("canvas");
  canvas.width = Math.max(1, Math.ceil(page.rect.width * factor));
  canvas.height = Math.max(1, Math.ceil(page.rect.height * factor));
  const context = canvas.getContext("2d");
  if (!context) throw new Error(msg("canvas.canvasExportIsUnavailableInThisBrowser"));
  const image = new Image();
  const url = URL.createObjectURL(page.blob);
  try {
    image.src = url;
    await image.decode();
    context.drawImage(image, 0, 0, canvas.width, canvas.height);
  } finally {
    URL.revokeObjectURL(url);
  }
  return canvas;
}

function canvasBlob(canvas: HTMLCanvasElement, mime = "image/png"): Promise<Blob> {
  return new Promise((resolve, reject) =>
    canvas.toBlob(
      (value) => (value ? resolve(value) : reject(new Error(msg("canvas.imageExportFailed")))),
      mime,
      0.95,
    ),
  );
}

export async function renderCanvas(
  document: CanvasDocument,
  load: (id: string) => Promise<Blob>,
  options: CanvasExportOptions = {},
): Promise<HTMLCanvasElement> {
  return rasterPage(
    await svgPage(document, canvasExportItems(document, options), load),
    options.scale,
  );
}

export function canvasPdf(jpeg: Uint8Array, width: number, height: number): Blob {
  return canvasPdfPages([{ jpeg, width, height }]);
}

export function canvasPdfPages(pages: { jpeg: Uint8Array; width: number; height: number }[]): Blob {
  if (!pages.length || pages.length > 300)
    throw new Error(msg("canvas.pdfExportsRequireBetween1And300Pages"));
  const encoder = new TextEncoder();
  const parts: Uint8Array[] = [];
  const offsets = [0];
  let length = 0;
  const append = (value: string | Uint8Array) => {
    const bytes = typeof value === "string" ? encoder.encode(value) : value;
    parts.push(bytes);
    length += bytes.length;
  };
  const object = (id: number, value: string) => {
    offsets[id] = length;
    append(`${id} 0 obj\n${value}\nendobj\n`);
  };
  append("%PDF-1.4\n");
  object(1, "<< /Type /Catalog /Pages 2 0 R >>");
  object(
    2,
    `<< /Type /Pages /Kids [${pages.map((_, index) => `${3 + index * 3} 0 R`).join(" ")}] /Count ${pages.length} >>`,
  );
  for (const [index, page] of pages.entries()) {
    const id = 3 + index * 3;
    const factor = Math.min(1, 14400 / page.width, 14400 / page.height);
    const width = Math.round(page.width * factor),
      height = Math.round(page.height * factor);
    object(
      id,
      `<< /Type /Page /Parent 2 0 R /MediaBox [0 0 ${width} ${height}] /Resources << /XObject << /Image ${id + 1} 0 R >> >> /Contents ${id + 2} 0 R >>`,
    );
    offsets[id + 1] = length;
    append(
      `${id + 1} 0 obj\n<< /Type /XObject /Subtype /Image /Width ${page.width} /Height ${page.height} /ColorSpace /DeviceRGB /BitsPerComponent 8 /Filter /DCTDecode /Length ${page.jpeg.length} >>\nstream\n`,
    );
    append(page.jpeg);
    append("\nendstream\nendobj\n");
    const commands = `q ${width} 0 0 ${height} 0 0 cm /Image Do Q\n`;
    object(
      id + 2,
      `<< /Length ${encoder.encode(commands).length} >>\nstream\n${commands}endstream`,
    );
  }
  const start = length;
  append(`xref\n0 ${offsets.length}\n0000000000 65535 f \n`);
  for (const offset of offsets.slice(1)) append(`${String(offset).padStart(10, "0")} 00000 n \n`);
  append(`trailer\n<< /Size ${offsets.length} /Root 1 0 R >>\nstartxref\n${start}\n%%EOF\n`);
  return new Blob(
    parts.map((part) => new Uint8Array(part).buffer),
    { type: "application/pdf" },
  );
}

export async function exportCanvas(
  document: CanvasDocument,
  format: "png" | "pdf" | "svg",
  load: (id: string) => Promise<Blob>,
  options: CanvasExportOptions = {},
): Promise<Blob> {
  const items = canvasExportItems(document, options);
  if (format === "svg") return (await svgPage(document, items, load)).blob;
  const frames =
    options.scope === "frames"
      ? items
          .filter((item) => item.kind === "frame")
          .sort((left, right) => left.y - right.y || left.x - right.x)
      : [];
  if (options.scope === "frames" && !frames.length)
    throw new Error(msg("canvas.addFramesBeforeExportingAPagePerFrame"));
  const pages = [];
  let total = 0;
  for (const frame of frames.length ? frames : [undefined]) {
    const subset = frame
      ? items.filter(
          (item) =>
            item.id === frame.id ||
            (item.x < frame.x + frame.width &&
              item.x + item.width > frame.x &&
              item.y < frame.y + frame.height &&
              item.y + item.height > frame.y),
        )
      : items;
    const canvas = await rasterPage(await svgPage(document, subset, load, frame), options.scale);
    const blob = await canvasBlob(canvas, format === "pdf" ? "image/jpeg" : "image/png");
    if (format === "png") return blob;
    total += blob.size;
    if (total > 128 * 1024 * 1024)
      throw new Error(msg("canvas.thisPDFExceeds128MiBExportFewerFrames"));
    pages.push({
      jpeg: new Uint8Array(await blob.arrayBuffer()),
      width: canvas.width,
      height: canvas.height,
    });
    canvas.width = 1;
    canvas.height = 1;
  }
  return canvasPdfPages(pages);
}
