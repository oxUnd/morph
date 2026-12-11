import { type CanvasDocument, type CanvasItem, canvasSchema } from "./canvas";

const equal = (left: unknown, right: unknown) => JSON.stringify(left) === JSON.stringify(right);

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
  const original = new Map(before.items.map((item) => [item.id, item]));
  const changed = new Set(
    after.items
      .filter(
        (item) =>
          original.has(item.id) &&
          !equal(semantic(item), semantic(original.get(item.id) as CanvasItem)),
      )
      .map((item) => item.id),
  );
  const edges = [...(before.edges ?? []), ...(after.edges ?? [])];
  const outputChanges = new Set(
    after.items
      .filter((item) => {
        const prior = original.get(item.id);
        return (
          item.kind === "generation" &&
          prior?.kind === "generation" &&
          (!equal(item.output_text, prior.output_text) ||
            !equal(item.output_ids, prior.output_ids) ||
            !equal(item.active_version, prior.active_version))
        );
      })
      .map((item) => item.id),
  );
  if (!equal(before.edges ?? [], after.edges ?? []))
    for (const edge of edges)
      if (
        !(before.edges ?? []).some((entry) => equal(entry, edge)) ||
        !(after.edges ?? []).some((entry) => equal(entry, edge))
      )
        changed.add(edge.target);
  for (const id of original.keys())
    if (!after.items.some((item) => item.id === id)) changed.add(id);
  for (let pass = 0; pass < after.items.length; pass++) {
    const size = changed.size;
    for (const edge of edges)
      if (changed.has(edge.source) || outputChanges.has(edge.source)) changed.add(edge.target);
    if (size === changed.size) break;
  }
  return {
    ...after,
    items: after.items.map((item) =>
      item.kind === "generation" && changed.has(item.id) && item.status === "completed"
        ? { ...item, status: "stale" }
        : item,
    ),
  };
}

export function mergeCanvas(
  base: CanvasDocument,
  local: CanvasDocument,
  remote: CanvasDocument,
  preferLocal = false,
): { document: CanvasDocument; conflicts: string[] } {
  const conflicts: string[] = [];
  function value(key: string, before: unknown, mine: unknown, theirs: unknown): unknown {
    if (equal(mine, before)) return theirs;
    if (equal(theirs, before) || equal(mine, theirs)) return mine;
    conflicts.push(key);
    return preferLocal ? mine : theirs;
  }
  const original = new Map(base.items.map((item) => [item.id, item]));
  const mine = new Map(local.items.map((item) => [item.id, item]));
  const theirs = new Map(remote.items.map((item) => [item.id, item]));
  const items: CanvasItem[] = [];
  for (const id of new Set([...theirs.keys(), ...mine.keys()])) {
    const before = original.get(id),
      left = mine.get(id),
      right = theirs.get(id);
    if (left && right && before) {
      const result: Record<string, unknown> = {};
      for (const key of new Set([...Object.keys(left), ...Object.keys(right)])) {
        const field = value(
          `${id}.${key}`,
          (before as unknown as Record<string, unknown>)[key],
          (left as unknown as Record<string, unknown>)[key],
          (right as unknown as Record<string, unknown>)[key],
        );
        if (field !== undefined) result[key] = field;
      }
      items.push(result as CanvasItem);
    } else {
      const item = value(id, before, left, right) as CanvasItem | undefined;
      if (item) items.push(item);
    }
  }
  const edges = value(
    "connections",
    base.edges,
    local.edges,
    remote.edges,
  ) as CanvasDocument["edges"];
  const settings = value(
    "settings",
    base.settings,
    local.settings,
    remote.settings,
  ) as CanvasDocument["settings"];
  const document = {
    ...remote,
    items,
    ...(edges ? { edges } : {}),
    ...(settings ? { settings } : {}),
  };
  const parsed = canvasSchema.safeParse(document);
  if (!parsed.success)
    return {
      document: preferLocal ? local : remote,
      conflicts: [...conflicts, "document structure"],
    };
  return { document: parsed.data, conflicts };
}

export function workflowOrder(document: CanvasDocument, targets: string[]): string[] {
  const items = new Map(document.items.map((item) => [item.id, item]));
  const order: string[] = [];
  const visited = new Set<string>();
  function visit(id: string) {
    if (visited.has(id)) return;
    visited.add(id);
    for (const edge of document.edges ?? []) if (edge.target === id) visit(edge.source);
    if (items.get(id)?.kind === "generation") order.push(id);
  }
  for (const id of targets) visit(id);
  return order;
}
