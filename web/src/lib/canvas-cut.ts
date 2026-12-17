import { msg } from "@/i18n";
import {
  bounds,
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
import { fileKey, type ManagedFile } from "./files";

export const cutSuffix = ".morph-cut.json";
export function isCut(file: ManagedFile) {
  return file.name.toLowerCase().endsWith(cutSuffix);
}
export function mediaType(file: ManagedFile) {
  const kind = file.mime.split("/")[0];
  return kind === "video" || kind === "image" || kind === "audio" ? kind : undefined;
}

export type CutSource = ManagedFile & { label?: string };
export type CutRequest = { card?: CanvasFileItem; files: ManagedFile[]; library: CutSource[] };

export function cutMedia(doc: CanvasDocument, items: CanvasItem[]) {
  const files = new Map<string, CutSource>();
  for (const item of items) {
    const source =
      item.kind === "file"
        ? item
        : item.kind === "generation"
          ? versionFile(doc, currentVersion(doc, item))
          : undefined;
    if (source && mediaType(source.file)) {
      const label = item.title?.trim() || source.title?.trim();
      files.set(fileKey(source.file), label ? { ...source.file, label } : source.file);
    }
  }
  return [...files.values()];
}

export function publishCut(
  doc: CanvasDocument,
  file: ManagedFile,
  title: string,
  previous?: CanvasFileItem,
): CanvasFileItem {
  const existing = previous && doc.items.find((i) => i.id === previous.id);
  if (
    previous &&
    (existing?.kind !== "file" ||
      existing.locked ||
      fileKey(existing.file) !== fileKey(previous.file) ||
      existing.file.version !== previous.file.version ||
      existing.file.modified_at !== previous.file.modified_at ||
      existing.title !== previous.title)
  )
    throw new Error(msg("cut.conflict"));
  if (!existing && canvasObjectCount(doc.items) >= CANVAS_LIMIT)
    throw new Error(msg("canvas.aCanvasCanContainUpToItems", { 0: CANVAS_LIMIT }));
  const area = bounds(canvasBoardItems(doc));
  const box = existing ?? {
    id: crypto.randomUUID(),
    x: area ? area.x + area.width + 48 : 0,
    y: area?.y ?? 0,
    width: 320,
    height: 212,
  };
  return { ...box, kind: "file", file: canvasFile(file), pinned: true, title };
}
