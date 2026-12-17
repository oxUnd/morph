import { msg } from "@/i18n";
import {
  bounds,
  type CanvasDocument,
  type CanvasItem,
  canvasOutputType,
  canvasSchema,
  intersects,
  type Point,
} from "./canvas";
import { type CanvasGeneration, creativeStep } from "./canvas-creative";

export interface Wire {
  ids: string[];
  reverse: boolean;
  replace?: string;
}

export function canLinkSelection(items: CanvasItem[], blocked: string[]) {
  return (
    items.length > 1 &&
    items.every((item) => item.kind !== "frame" && !item.locked && !blocked.includes(item.id))
  );
}

export function createBesideSelection(
  doc: CanvasDocument,
  selection: CanvasItem[],
  layout: CanvasItem[],
  modality: CanvasGeneration["modality"],
  blocked: string[],
) {
  const ids = selection.map((item) => item.id);
  const box = bounds(layout.filter((item) => ids.includes(item.id))) ?? bounds(selection);
  if (!box) throw new Error(msg("canvas.cannotAddStep"));
  const next = createLinked(doc, ids, modality, { x: box.x + box.width + 64, y: box.y }, blocked);
  const card = next.document.items.at(-1);
  if (!card) throw new Error(msg("canvas.cannotAddStep"));
  // Leave the existing board in place when several drafts share the same sources.
  for (const item of [...layout].sort((a, b) => a.y - b.y)) {
    if (item.kind !== "frame" && intersects(card, item))
      card.y = Math.min(99_600, item.y + item.height + 48);
  }
  return next;
}

export function wireDocument(doc: CanvasDocument, wire: Wire, id: string, blocked: string[]) {
  const edges = doc.edges ?? [];
  const old = edges.find((edge) => edge.id === wire.replace);
  if (wire.replace && !old) throw new Error(msg("canvas.theConnectionHasChanged"));
  const nodes = new Map(doc.items.map((item) => [item.id, item]));
  for (const key of [...wire.ids, id, ...(old ? [old.source, old.target] : [])]) {
    const item = nodes.get(key);
    if (!item || item.locked || blocked.includes(key))
      throw new Error(msg("canvas.chooseUnlockedCardsOutsideTheActiveWorkflow"));
  }
  const retained = edges.filter((edge) => edge !== old);
  const added = wire.ids.map((key) => {
    const source = wire.reverse ? id : key;
    const target = wire.reverse ? key : id;
    const type = canvasOutputType(nodes.get(source));
    if (old?.type && wire.reverse && type !== old.type)
      throw new Error(msg("canvas.chooseAnInputOfTheSameType"));

    return { ...old, id: old?.id ?? crypto.randomUUID(), source, target, type };
  });
  const result = canvasSchema.safeParse({ ...doc, edges: [...retained, ...added] });
  if (!result.success) throw new Error(result.error.issues[0].message);
  return result.data;
}

export function createLinked(
  doc: CanvasDocument,
  ids: string[],
  modality: CanvasGeneration["modality"],
  point: Point,
  blocked: string[],
  insert?: string,
) {
  const old = doc.edges?.find((edge) => edge.id === insert);
  if (insert && !old) throw new Error(msg("canvas.theConnectionHasChanged"));
  const created = creativeStep(doc, ids, modality, "");
  const node = created.document.items.at(-1);
  if (!node) throw new Error(msg("canvas.cannotAddStep"));
  node.x = Math.max(-100000, Math.min(100000, point.x));
  node.y = Math.max(-100000, Math.min(100000, point.y));
  const next = wireDocument(
    { ...created.document, edges: doc.edges },
    { ids, reverse: false },
    node.id,
    blocked,
  );
  return {
    id: node.id,
    document: old
      ? wireDocument(next, { ids: [old.target], reverse: true, replace: old.id }, node.id, blocked)
      : next,
  };
}

export function wireHit(items: CanvasItem[], point: Point, zoom = 1) {
  return items
    .slice()
    .reverse()
    .find(
      (item) =>
        item.kind !== "frame" &&
        point.x >= item.x - 10 / zoom &&
        point.y >= item.y &&
        point.x <= item.x + item.width + 10 / zoom &&
        point.y <= item.y + item.height,
    );
}
