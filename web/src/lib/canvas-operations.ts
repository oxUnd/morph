import { z } from "zod";
import { CANVAS_TOTAL_LIMIT, type CanvasDocument, type CanvasItem, canvasSchema } from "./canvas";
import { invalidateCanvas, mergeCanvasHistory } from "./canvas-document";

type Edge = NonNullable<CanvasDocument["edges"]>[number];
type Row = { id: string };

interface Patch {
  id: string;
  set: Record<string, unknown>;
  unset?: string[];
}

interface Changes<T extends Row> {
  add?: T[];
  patch?: Patch[];
  remove?: string[];
  order?: string[];
}

/** One atomic operation on a particular canvas revision. Omission preserves a
 * collection, null removes an optional one. Appends need no order vector. */
export interface CanvasDelta {
  v: 1;
  items?: Changes<CanvasItem>;
  edges?: Changes<Edge> | null;
  settings?: CanvasDocument["settings"] | null;
}

const id = z.string().min(1).max(200);
const field = z
  .string()
  .regex(/^[a-z][a-z_]*$/)
  .max(64)
  .refine((name) => name !== "id" && name !== "constructor" && name !== "prototype");
const patch = z.strictObject({
  id,
  set: z.record(field, z.unknown()),
  unset: z.array(field).max(64).optional(),
});
function changes(limit: number) {
  return z.strictObject({
    add: z.array(z.looseObject({ id })).max(limit).optional(),
    patch: z.array(patch).max(limit).optional(),
    remove: z.array(id).max(limit).optional(),
    order: z.array(id).max(limit).optional(),
  });
}

const deltaSchema = z.strictObject({
  v: z.literal(1),
  items: changes(CANVAS_TOTAL_LIMIT).optional(),
  edges: changes(900).nullish(),
  settings: z
    .strictObject({
      snap: z.boolean().optional(),
      autoCollect: z.boolean().optional(),
    })
    .nullish(),
});

function diffRows<T extends Row>(base: T[], next: T[]): Changes<T> {
  const original = new Map(base.map((item) => [item.id, item]));
  const retained = new Set(next.map((item) => item.id));
  if (original.size !== base.length || retained.size !== next.length)
    throw new Error("Canvas operations require unique IDs.");
  const remove = base.filter((item) => !retained.has(item.id)).map((item) => item.id);
  const add: T[] = [];
  const patch: Patch[] = [];
  for (const item of next) {
    const prior = original.get(item.id);
    if (!prior) {
      add.push(item);
      continue;
    }
    if (prior === item) continue;
    const before: Record<string, unknown> = prior;
    const after: Record<string, unknown> = item;
    const set: Record<string, unknown> = {};
    const unset: string[] = [];
    for (const key of new Set([...Object.keys(before), ...Object.keys(after)])) {
      if (before[key] === after[key] || JSON.stringify(before[key]) === JSON.stringify(after[key]))
        continue;
      if (after[key] === undefined) unset.push(key);
      else set[key] = after[key];
    }
    if ("x" in set || "y" in set) Object.assign(set, { x: after.x, y: after.y });
    if ("width" in set || "height" in set)
      Object.assign(set, { width: after.width, height: after.height });
    if (unset.length || Object.keys(set).length)
      patch.push({ id: item.id, set, ...(unset.length && { unset }) });
  }
  const natural = [...base.filter((item) => retained.has(item.id)), ...add];
  const reordered = next.some((item, index) => item.id !== natural[index].id);
  return {
    ...(add.length && { add }),
    ...(patch.length && { patch }),
    ...(remove.length && { remove }),
    ...(reordered && { order: next.map((item) => item.id) }),
  };
}

export function diffCanvas(base: CanvasDocument, next: CanvasDocument): CanvasDelta {
  const delta: CanvasDelta = { v: 1 };
  const items = diffRows(base.items, next.items);
  if (Object.keys(items).length) delta.items = items;
  if (next.edges) {
    const edges = diffRows(base.edges ?? [], next.edges);
    if (!base.edges || Object.keys(edges).length) delta.edges = edges;
  } else if (base.edges) delta.edges = null;
  if (JSON.stringify(base.settings) !== JSON.stringify(next.settings))
    delta.settings = next.settings ?? null;
  return delta;
}

function applyRows(base: Row[], changes: Changes<Row>): Row[] {
  const rows = new Map(base.map((item) => [item.id, item]));
  if (rows.size !== base.length) throw new Error("Ambiguous canvas IDs.");
  const touched = new Set<string>();
  function check(id: string, existing: boolean) {
    if (touched.has(id) || rows.has(id) !== existing)
      throw new Error("Duplicate or invalid canvas operation target.");
    touched.add(id);
  }
  for (const id of changes.remove ?? []) {
    check(id, true);
    rows.delete(id);
  }
  for (const item of changes.add ?? []) {
    check(item.id, false);
    rows.set(item.id, item);
  }
  for (const { id, set, unset } of changes.patch ?? []) {
    check(id, true);
    const row = { ...rows.get(id), ...set, id };
    for (const key of unset ?? []) {
      if (Object.hasOwn(set, key) || !Object.hasOwn(row, key))
        throw new Error("Invalid canvas field removal.");
      Reflect.deleteProperty(row, key);
    }
    rows.set(id, row);
  }
  if (!changes.order) return Array.from(rows.values());
  if (changes.order.length !== rows.size || new Set(changes.order).size !== rows.size)
    throw new Error("Invalid canvas ordering.");
  return changes.order.map((id) => {
    const item = rows.get(id);
    if (!item) throw new Error("Unknown canvas ordering target.");
    return item;
  });
}

/** Decode untrusted operations and validate the resulting graph as a unit.
 * A batch can add a frame and group a child regardless of operation order. */
export function applyDelta(base: CanvasDocument, input: unknown): CanvasDocument {
  const delta = deltaSchema.parse(input);
  const items = delta.items ? applyRows(base.items, delta.items) : base.items;
  const edges =
    delta.edges === undefined
      ? base.edges
      : delta.edges === null
        ? undefined
        : applyRows(base.edges ?? [], delta.edges);
  const settings = delta.settings === undefined ? base.settings : delta.settings;
  const document = canvasSchema.parse({
    format: base.format,
    version: base.version,
    items,
    ...(edges && { edges }),
    ...(settings && { settings }),
  });
  // The legacy board decoder tolerates extra fields. Do not silently accept a
  // misspelled operation, which would make a replay differ from its sender.
  function checkFields(rows: Row[], parsed: Row[]) {
    for (const [index, row] of rows.entries()) {
      if (Object.keys(row).some((key) => !Object.hasOwn(parsed[index], key)))
        throw new Error("Unknown canvas field.");
    }
  }
  if (delta.items) checkFields(items, document.items);
  if (edges && delta.edges) checkFields(edges, document.edges ?? []);
  return document;
}

export function rebaseHistory(
  previousBase: CanvasDocument,
  entry: CanvasDocument,
  remote: CanvasDocument,
): CanvasDocument {
  const restored = mergeCanvasHistory(previousBase, entry, remote);
  return invalidateCanvas(remote, restored);
}
