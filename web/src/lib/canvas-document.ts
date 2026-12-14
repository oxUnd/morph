import { type CanvasDocument, type CanvasItem, canvasSchema } from "./canvas";
import { taskOf } from "./canvas-tasks";

const equal = (left: unknown, right: unknown) =>
  left === right || JSON.stringify(left) === JSON.stringify(right);

function semantic(item: CanvasItem) {
  if (item.kind === "note") return { kind: item.kind, text: item.text };
  if (item.kind === "file") return { kind: item.kind, file: item.file };
  if (item.kind === "generation")
    return {
      kind: item.kind,
      modality: item.modality,
      prompt: item.prompt,
      settings: item.settings,
    };
  return { kind: item.kind };
}

export function invalidateCanvas(before: CanvasDocument, after: CanvasDocument): CanvasDocument {
  const original = rowsById(before.items);
  const changed = new Set<string>();
  const outputs = new Set<string>();
  for (const item of after.items) {
    const prior = original.get(item.id);
    original.delete(item.id);
    if (!prior || prior === item) continue;
    if (!equal(semantic(item), semantic(prior))) changed.add(item.id);
    if (
      item.kind === "generation" &&
      prior.kind === "generation" &&
      (item.output_text !== prior.output_text ||
        !equal(item.output_ids, prior.output_ids) ||
        item.active_version !== prior.active_version)
    )
      outputs.add(item.id);
  }
  for (const id of original.keys()) changed.add(id);

  // The same invalidation runs for every rebased undo entry. Index each
  // wire once and propagate to descendants in both the old and new graphs.
  const targets = new Map<string, string[]>();
  const old = rowsById(before.edges ?? []);
  const next = rowsById(after.edges ?? []);
  for (const edge of [...old.values(), ...next.values()]) {
    const list = targets.get(edge.source);
    if (list) list.push(edge.target);
    else targets.set(edge.source, [edge.target]);
    if (outputs.has(edge.source) || !equal(old.get(edge.id), next.get(edge.id)))
      changed.add(edge.target);
  }
  // Set iteration also visits newly added descendants.
  for (const id of changed) for (const target of targets.get(id) ?? []) changed.add(target);
  return {
    ...after,
    items: after.items.map((item) =>
      item.kind === "generation" && changed.has(item.id) && item.status === "completed"
        ? { ...item, status: "stale" }
        : item,
    ),
  };
}

type Row = { id: string };
type Policy = "review" | "local" | "ordered" | "history";

function rowsById<T extends Row>(rows: T[]) {
  const indexed = new Map(rows.map((item) => [item.id, item]));
  if (indexed.size !== rows.length) throw new Error("Canvas IDs must be unique.");
  return indexed;
}

/** The primary order supplies stacking order. Insert secondary-only rows at
 * their next surviving sibling instead of moving them all to the end. */
function weave<T extends Row>(rows: Map<string, T>, primary: T[], secondary: T[]): T[] {
  const shared = new Set(primary.map((item) => item.id));
  const preceding = new Map<string, T[]>();
  let pending: T[] = [];
  for (const { id } of secondary) {
    const item = rows.get(id);
    if (!item) continue;
    if (!shared.has(id)) pending.push(item);
    else if (pending.length) {
      preceding.set(id, pending);
      pending = [];
    }
  }
  const result: T[] = [];
  for (const { id } of primary) {
    const item = rows.get(id);
    if (item) result.push(...(preceding.get(id) ?? []), item);
  }
  return result.concat(pending);
}

function combine(
  base: CanvasDocument,
  local: CanvasDocument,
  remote: CanvasDocument,
  policy: Policy,
): { document: CanvasDocument; conflicts: string[] } {
  const conflicts: string[] = [];
  const preferLocal = policy === "local" || policy === "ordered";
  function value<T>(key: string, before: T, mine: T, theirs: T): T {
    if (equal(mine, before)) return theirs;
    if (equal(theirs, before) || equal(mine, theirs)) return mine;
    conflicts.push(key);
    return preferLocal ? mine : theirs;
  }

  function fields(
    path: string,
    before: Record<string, unknown>,
    mine: Record<string, unknown>,
    theirs: Record<string, unknown>,
  ) {
    const result: Record<string, unknown> = {};
    const keys = new Set([...Object.keys(mine), ...Object.keys(theirs)]);
    // Operations carry coupled coordinates. Older HTTP drafts have no
    // gesture information and still resolve independent axes separately.
    if ("kind" in before && (policy === "ordered" || policy === "history")) {
      const position = ["x", "y"];
      const size = ["width", "height"];
      const changed = (row: Record<string, unknown>, names: string[]) =>
        names.some((name) => row[name] !== before[name]);
      const resize = [mine, theirs].some((row) => changed(row, position) && changed(row, size));
      const drop = [mine, theirs].some((row) => changed(row, position) && changed(row, ["group"]));
      if (drop) position.push("group");
      for (const names of resize ? [position.concat(size)] : [position, size]) {
        const different = names.find((name) => mine[name] !== theirs[name]);
        const read = (row: Record<string, unknown>) => names.map((name) => row[name]);
        const geometry = value(`${path}.${different}`, read(before), read(mine), read(theirs));
        names.forEach((name, index) => {
          if (geometry[index] !== undefined) result[name] = geometry[index];
          keys.delete(name);
        });
      }
    }
    for (const key of keys) {
      const name = `${path}.${key}`;
      const field =
        key === "settings"
          ? settings(name, before[key], mine[key], theirs[key])
          : value(name, before[key], mine[key], theirs[key]);
      if (field !== undefined) result[key] = field;
    }
    return result;
  }

  function settings(path: string, before: unknown, mine: unknown, theirs: unknown) {
    if (equal(mine, before) || equal(theirs, before) || equal(mine, theirs))
      return value(path, before, mine, theirs);
    // Each setting is independent. Structured values (mask, edits) must
    // describe one complete region, so keep those atomic.
    const record = (input: unknown) => (input ?? {}) as Record<string, unknown>;
    const merged = fields(path, record(before), record(mine), record(theirs));
    return Object.keys(merged).length || (mine && theirs) ? merged : undefined;
  }

  function mergeRows<T extends Row>(name: string, original: T[], left: T[], right: T[]) {
    const old = rowsById(original);
    const mine = rowsById(left);
    const theirs = rowsById(right);
    const merged = new Map<string, T>();
    for (const id of new Set([...theirs.keys(), ...mine.keys()])) {
      const before = old.get(id),
        a = mine.get(id),
        b = theirs.get(id);
      if (policy === "ordered" && before && (!a || !b)) continue;
      const key = name === "items" ? id : `edges.${id}`;
      if (!a || !b || !before) {
        const item = value(key, before, a, b);
        if (item) merged.set(id, item);
      } else if (equal(a, before)) merged.set(id, b);
      else if (equal(b, before) || equal(a, b)) merged.set(id, a);
      else merged.set(id, fields(key, before, a, b) as T);
    }
    const common = (rows: T[]) =>
      rows.map((row) => row.id).filter((id) => old.has(id) && mine.has(id) && theirs.has(id));
    const localOrder = common(left),
      remoteOrder = common(right);
    const order = value(`${name}.order`, common(original), localOrder, remoteOrder);
    return order === localOrder ? weave(merged, left, right) : weave(merged, right, left);
  }

  let items = mergeRows("items", base.items, local.items, remote.items);
  let edges = mergeRows("edges", base.edges ?? [], local.edges ?? [], remote.edges ?? []);
  if (policy === "ordered" || policy === "history") {
    if (policy === "history") {
      // A collaborator can make a newly created node indispensable by
      // attaching a wire or grouping a child. Undo must preserve their work.
      const present = rowsById(items);
      const peers = rowsById(remote.items);
      const needed = new Set(edges.flatMap((edge) => [edge.source, edge.target]));
      for (const item of items) if (item.group) needed.add(item.group);
      for (const id of needed) {
        const row = peers.get(id);
        if (present.has(id) || !row) continue;
        present.set(id, row);
        if (row.group) needed.add(row.group);
      }
      if (present.size !== items.length) items = weave(present, items, remote.items);
    }
    const surviving = rowsById(items);
    items = items.map((item) =>
      item.group && !surviving.has(item.group) ? { ...item, group: undefined } : item,
    );
    edges = edges.filter((edge) => surviving.has(edge.source) && surviving.has(edge.target));
  }
  const keepEdges =
    edges.length || value("edges.present", !!base.edges, !!local.edges, !!remote.edges);
  const options = settings("settings", base.settings, local.settings, remote.settings);
  const parsed = canvasSchema.safeParse({
    format: base.format,
    version: base.version,
    items,
    ...(keepEdges && { edges }),
    ...(options ? { settings: options } : {}),
  });
  if (!parsed.success) {
    if (policy === "ordered") throw new Error(parsed.error.issues[0].message);
    return {
      document: preferLocal ? local : remote,
      conflicts: [...conflicts, "document structure"],
    };
  }
  return { document: parsed.data, conflicts };
}

export function mergeCanvas(
  base: CanvasDocument,
  local: CanvasDocument,
  remote: CanvasDocument,
  preferLocal = false,
) {
  return combine(base, local, remote, preferLocal ? "local" : "review");
}

/** The server has already serialized this operation after remote. Stale
 * writes to deleted IDs cannot bring those items or connections back. */
export function mergeOrderedCanvas(
  base: CanvasDocument,
  local: CanvasDocument,
  remote: CanvasDocument,
): CanvasDocument {
  return combine(base, local, remote, "ordered").document;
}

export function mergeCanvasHistory(
  previousBase: CanvasDocument,
  entry: CanvasDocument,
  remote: CanvasDocument,
): CanvasDocument {
  return combine(previousBase, entry, remote, "history").document;
}

export function workflowOrder(document: CanvasDocument, targets: string[]): string[] {
  const items = new Map(document.items.map((item) => [item.id, item]));
  const order: string[] = [];
  const visited = new Set<string>();
  function visit(id: string) {
    if (visited.has(id)) return;
    visited.add(id);
    if (taskOf(items.get(id))) {
      if (targets.includes(id)) order.push(id);
      return;
    }
    for (const edge of document.edges ?? []) if (edge.target === id) visit(edge.source);
    if (items.get(id)?.kind === "generation") order.push(id);
  }
  for (const id of targets) visit(id);
  return order;
}
