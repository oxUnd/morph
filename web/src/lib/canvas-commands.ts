import { msg } from "@/i18n";
import {
  bounds,
  CANVAS_LIMIT,
  type CanvasDocument,
  type CanvasItem,
  canvasObjectCount,
  canvasSchema,
  canvasSelection,
  type Point,
} from "./canvas";
import { remapSources } from "./canvas-follow";

export function duplicateCanvasItems(document: CanvasDocument, selected: string[]): CanvasDocument {
  const ids = canvasSelection(document.items, selected);
  const source = document.items.filter((item) => ids.has(item.id));
  if (canvasObjectCount(document.items) + source.length > CANVAS_LIMIT)
    throw new Error(msg("canvas.aCanvasCanContainUpToItems", { 0: CANVAS_LIMIT }));
  const replacements = new Map(source.map((item) => [item.id, crypto.randomUUID()]));
  const copies = source.map((item) => ({
    ...item,
    id: replacements.get(item.id),
    x: Math.min(100_000, item.x + 32),
    y: Math.min(100_000, item.y + 32),
    group: item.group ? replacements.get(item.group) : undefined,
    ...(item.kind === "file" ? { pinned: true } : {}),
    provenance: item.provenance
      ? {
          ...item.provenance,
          parent_id: replacements.get(item.provenance.parent_id ?? "") ?? item.provenance.parent_id,
        }
      : undefined,
    ...(item.kind === "generation"
      ? {
          settings: remapSources(item.settings, (id) => replacements.get(id)),
          status: "stale",
          run_turn_id: undefined,
          fingerprint: undefined,
          output_ids: item.output_ids?.flatMap((id) => replacements.get(id) ?? []),
          versions: undefined,
          active_version: undefined,
          final_version: undefined,
          output_text: undefined,
        }
      : {}),
  }));
  return canvasSchema.parse({
    ...document,
    items: [...document.items, ...copies],
    edges: [
      ...(document.edges ?? []),
      ...(document.edges ?? [])
        .filter((edge) => ids.has(edge.target))
        .map((edge) => ({
          ...edge,
          id: crypto.randomUUID(),
          source: replacements.get(edge.source) ?? edge.source,
          target: replacements.get(edge.target),
        })),
    ],
  });
}

export function createCanvasItem(kind: "note" | "image" | "frame", point: Point): CanvasItem {
  const geometry = {
    id: crypto.randomUUID(),
    x: Math.max(-100_000, Math.min(100_000, point.x)),
    y: Math.max(-100_000, Math.min(100_000, point.y)),
    width: kind === "frame" ? 600 : kind === "note" ? 280 : 360,
    height: kind === "frame" ? 400 : kind === "note" ? 220 : 440,
  };
  return kind === "note"
    ? { ...geometry, kind, text: "" }
    : kind === "frame"
      ? { ...geometry, kind, title: msg("canvas.untitledFrame") }
      : { ...geometry, kind: "generation", modality: "image", prompt: "", status: "idle" };
}

export function groupCanvasItems(
  document: CanvasDocument,
  selected: string[],
): { document: CanvasDocument; id: string } {
  const members = document.items.filter((item) => selected.includes(item.id));
  const rect = bounds(members);
  if (!rect || rect.width > 2352 || rect.height > 2328)
    throw new Error(msg("canvas.selectASmallerGroupOfItemsToFit"));
  const frame = {
    ...createCanvasItem("frame", { x: rect.x - 24, y: rect.y - 48 }),
    width: rect.width + 48,
    height: rect.height + 72,
  };
  return {
    document: canvasSchema.parse({
      ...document,
      items: [
        ...document.items.map((item) =>
          selected.includes(item.id) ? { ...item, group: frame.id } : item,
        ),
        frame,
      ],
    }),
    id: frame.id,
  };
}
