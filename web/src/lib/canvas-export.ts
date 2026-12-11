import {
  bounds,
  CANVAS_CARD_HEADER_HEIGHT,
  CANVAS_CARD_TITLE_SIZE,
  type CanvasDocument,
} from "./canvas";

import { canvasBoardItems, currentVersion, versionFile } from "./canvas-creative";

export function downloadCanvas(blob: Blob, name: string) {
  const url = URL.createObjectURL(blob);
  const link = document.createElement("a");
  link.href = url;
  link.download = name;
  link.click();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}

function text(
  context: CanvasRenderingContext2D,
  value: string,
  x: number,
  y: number,
  width: number,
  height: number,
  lineHeight = 19,
) {
  let line = "",
    baseline = y + lineHeight;
  for (const character of value) {
    if (character === "\n" || context.measureText(line + character).width > width) {
      context.fillText(line, x, baseline);
      baseline += lineHeight;
      line = "";
      if (baseline > y + height) return;
    }
    if (character !== "\n") line += character;
  }
  if (baseline <= y + height) context.fillText(line, x, baseline);
}

export async function renderCanvas(
  document: CanvasDocument,
  load: (id: string) => Promise<Blob>,
): Promise<HTMLCanvasElement> {
  const items = canvasBoardItems(document);
  const rect = bounds(items) ?? { x: 0, y: 0, width: 640, height: 360 };
  const scale = Math.min(2, 4096 / (rect.width + 64), 4096 / (rect.height + 64));
  const canvas = window.document.createElement("canvas");
  canvas.width = Math.ceil((rect.width + 64) * scale);
  canvas.height = Math.ceil((rect.height + 64) * scale);
  const context = canvas.getContext("2d");
  if (!context) throw new Error("Canvas export is unavailable in this browser.");
  context.fillStyle = "#f7f8f6";
  context.fillRect(0, 0, canvas.width, canvas.height);
  context.scale(scale, scale);
  context.translate(32 - rect.x, 32 - rect.y);
  const connections = () => {
    context.strokeStyle = "#24736a";
    for (const edge of document.edges ?? []) {
      const source = document.items.find((item) => item.id === edge.source);
      const target = document.items.find((item) => item.id === edge.target);
      if (!source || !target) continue;
      context.beginPath();
      context.moveTo(source.x + source.width, source.y + source.height / 2);
      context.lineTo(target.x, target.y + target.height / 2);
      context.stroke();
    }
  };
  let connected = false;
  for (const item of [...items].sort(
    (left, right) => Number(right.kind === "frame") - Number(left.kind === "frame"),
  )) {
    if (!connected && item.kind !== "frame") {
      connections();
      connected = true;
    }
    context.fillStyle = item.kind === "frame" ? "#e6eeeb" : "#ffffff";
    context.strokeStyle = "#cbd5d1";
    context.fillRect(item.x, item.y, item.width, item.height);
    context.strokeRect(item.x, item.y, item.width, item.height);
    const label =
      item.title ||
      (item.kind === "note"
        ? "Note"
        : item.kind === "frame"
          ? item.title
          : item.kind === "file"
            ? item.file.name
            : `${item.modality} · ${item.status ?? "idle"}`);
    context.fillStyle = "#24574e";
    const header = CANVAS_CARD_HEADER_HEIGHT;
    context.font = `${CANVAS_CARD_TITLE_SIZE}px sans-serif`;
    text(context, label, item.x + 8, item.y + 4, item.width - 16, header - 4, 14);
    const output =
      item.kind === "generation"
        ? versionFile(document, currentVersion(document, item))
        : undefined;
    const imageFile = item.kind === "file" ? item : output;
    if (imageFile?.file.mime.startsWith("image/")) {
      try {
        const blob = await load(imageFile.id);
        const url = URL.createObjectURL(blob);
        try {
          const image = new Image();
          image.src = url;
          await image.decode();
          const fit = Math.min(
            (item.width - 16) / image.naturalWidth,
            (item.height - header - 8) / image.naturalHeight,
          );
          const width = image.naturalWidth * fit,
            height = image.naturalHeight * fit;
          context.drawImage(
            image,
            item.x + (item.width - width) / 2,
            item.y + header + (item.height - header - height) / 2,
            width,
            height,
          );
        } finally {
          URL.revokeObjectURL(url);
        }
      } catch {
        throw new Error(
          `Could not export ${imageFile.file.name}. Restore file access before exporting.`,
        );
      }
    } else {
      const content =
        item.kind === "note"
          ? item.text
          : item.kind === "generation"
            ? [item.prompt, item.output_text].filter(Boolean).join("\n\n")
            : item.kind === "file"
              ? `${item.file.mime}\n${item.file.name}`
              : "";
      context.fillStyle = "#263b35";
      context.font = "14px sans-serif";
      text(
        context,
        content,
        item.x + 14,
        item.y + header + 6,
        item.width - 28,
        item.height - header - 20,
      );
    }
  }
  return canvas;
}

/* A single-page PDF embeds the rendered JPEG with exact byte offsets. */
export function canvasPdf(jpeg: Uint8Array, width: number, height: number): Blob {
  const encoder = new TextEncoder();
  const parts: Uint8Array[] = [];
  const offsets = [0];
  let length = 0;
  function append(value: string | Uint8Array) {
    const bytes = typeof value === "string" ? encoder.encode(value) : value;
    parts.push(bytes);
    length += bytes.length;
  }
  function object(id: number, value: string) {
    offsets[id] = length;
    append(`${id} 0 obj\n${value}\nendobj\n`);
  }
  const scale = Math.min(1, 14400 / width, 14400 / height);
  const pageWidth = Math.round(width * scale),
    pageHeight = Math.round(height * scale);
  append("%PDF-1.4\n");
  object(1, "<< /Type /Catalog /Pages 2 0 R >>");
  object(2, "<< /Type /Pages /Kids [3 0 R] /Count 1 >>");
  object(
    3,
    `<< /Type /Page /Parent 2 0 R /MediaBox [0 0 ${pageWidth} ${pageHeight}] /Resources << /XObject << /Image 4 0 R >> >> /Contents 5 0 R >>`,
  );
  offsets[4] = length;
  append(
    `4 0 obj\n<< /Type /XObject /Subtype /Image /Width ${width} /Height ${height} /ColorSpace /DeviceRGB /BitsPerComponent 8 /Filter /DCTDecode /Length ${jpeg.length} >>\nstream\n`,
  );
  append(jpeg);
  append("\nendstream\nendobj\n");
  const commands = `q ${pageWidth} 0 0 ${pageHeight} 0 0 cm /Image Do Q\n`;
  object(5, `<< /Length ${encoder.encode(commands).length} >>\nstream\n${commands}endstream`);
  const start = length;
  append("xref\n0 6\n0000000000 65535 f \n");
  for (const offset of offsets.slice(1)) append(`${String(offset).padStart(10, "0")} 00000 n \n`);
  append(`trailer\n<< /Size 6 /Root 1 0 R >>\nstartxref\n${start}\n%%EOF\n`);
  return new Blob(
    parts.map((part) => new Uint8Array(part).buffer),
    { type: "application/pdf" },
  );
}

export async function exportCanvas(
  document: CanvasDocument,
  format: "png" | "pdf",
  load: (id: string) => Promise<Blob>,
): Promise<Blob> {
  const canvas = await renderCanvas(document, load);
  const blob = await new Promise<Blob>((resolve, reject) =>
    canvas.toBlob(
      (value) => (value ? resolve(value) : reject(new Error("Image export failed."))),
      format === "pdf" ? "image/jpeg" : "image/png",
      0.95,
    ),
  );
  return format === "pdf"
    ? canvasPdf(new Uint8Array(await blob.arrayBuffer()), canvas.width, canvas.height)
    : blob;
}
