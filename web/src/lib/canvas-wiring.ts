import { msg } from "@/i18n";
import {
  type CanvasDocument,
  type CanvasItem,
  canvasOutputType,
  canvasSchema,
  type Point,
} from "./canvas";
import { type CanvasGeneration, creativeStep } from "./canvas-creative";

export interface Wire {
  ids: string[];
  reverse: boolean;
  replace?: string;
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
