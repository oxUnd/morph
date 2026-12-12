/* Shared deterministic layout policy for browser workers and native QuickJS. */
export function layoutCanvasGraph(document, options, dagre) {
  const items = document.items.map((item) => {
    const versions = item.versions || [];
    const version =
      versions.find((value) => value.id === item.active_version) ||
      [...versions].reverse().find((value) => item.output_ids?.includes(value.file_id)) ||
      versions.at(-1);
    const fileId = item.kind === "file" ? item.id : version?.file_id || item.output_ids?.[0];
    const size = options.image_sizes?.[fileId];
    return size
      ? { ...item, height: Math.max(item.height, (item.width * size.height) / size.width + 400) }
      : item;
  });
  const byId = new Map(items.map((item) => [item.id, item]));
  const owners = new Map();
  for (const item of items) {
    if (item.kind !== "generation") continue;
    for (const id of [
      ...(item.output_ids || []),
      ...(item.versions || []).map((version) => version.file_id),
    ])
      if (id) owners.set(id, item.id);
    for (const file of items)
      if (file.kind === "file" && file.provenance?.parent_id === item.id)
        owners.set(file.id, item.id);
  }
  const fileKey = (item) => JSON.stringify([item.file?.root, item.file?.path]);
  const assetOwners = new Map();
  const artifactOwners = new Map();
  for (const item of items) {
    if (item.kind !== "file" || !owners.has(item.id)) continue;
    assetOwners.set(fileKey(item), owners.get(item.id));
    if (item.file?.artifact) artifactOwners.set(item.file.artifact, owners.get(item.id));
  }
  const aliases = new Map();
  const artifacts = new Map();
  const visible = items.filter((item) => {
    if (item.kind !== "file" || item.pinned) return true;
    const owner =
      owners.get(item.id) ||
      assetOwners.get(fileKey(item)) ||
      artifactOwners.get(item.file?.artifact);
    const prior = owner || aliases.get(fileKey(item)) || artifacts.get(item.file?.artifact);
    if (prior) {
      owners.set(item.id, prior);
      return false;
    }
    aliases.set(fileKey(item), item.id);
    if (item.file?.artifact) artifacts.set(item.file.artifact, item.id);
    return true;
  });
  const rootOf = (item) => {
    let root = item;
    for (let depth = 0; root.group && depth < items.length; depth++) {
      const parent = byId.get(root.group);
      if (!parent) break;
      root = parent;
    }
    return root.id;
  };
  const visibleId = (id) => {
    const item = byId.get(id);
    if (!item) throw new Error("A requested canvas card no longer exists.");
    return rootOf(byId.get(item.kind === "file" && !item.pinned ? owners.get(id) : id) || item);
  };
  const units = new Map();
  for (const item of visible) {
    const id = rootOf(item);
    const unit = units.get(id) || {
      id,
      members: [],
      x: Infinity,
      y: Infinity,
      right: -Infinity,
      bottom: -Infinity,
    };
    unit.members.push(item);
    unit.x = Math.min(unit.x, item.x);
    unit.y = Math.min(unit.y, item.y);
    unit.right = Math.max(unit.right, item.x + item.width);
    unit.bottom = Math.max(unit.bottom, item.y + item.height);
    units.set(id, unit);
  }
  const chosen = options.node_ids?.length
    ? new Set(options.node_ids.map(visibleId))
    : new Set(units.keys());
  const movable = [...units.values()].filter(
    (unit) =>
      chosen.has(unit.id) &&
      !items.some((item) => rootOf(item) === unit.id && (item.locked || item.status === "running")),
  );
  const moving = new Set(movable.map((unit) => unit.id));
  const skipped = [...chosen].filter((id) => !moving.has(id)).length;
  if (!movable.length) return { positions: [], moved_count: 0, skipped_count: skipped };
  const graph = new dagre.graphlib.Graph();
  graph.setGraph({
    rankdir: options.direction === "down" ? "TB" : "LR",
    ranksep: 160,
    nodesep: 64,
    edgesep: 24,
    ranker: "longest-path",
  });
  graph.setDefaultEdgeLabel(() => ({}));
  /* The document order is stable; an explicit selection may supply reading order. */
  if (options.node_ids?.length) {
    const priority = new Map([...chosen].map((id, index) => [id, index]));
    movable.sort((left, right) => priority.get(left.id) - priority.get(right.id));
  }
  for (const unit of movable)
    graph.setNode(unit.id, { width: unit.right - unit.x, height: unit.bottom - unit.y });
  const edges = [...(document.edges || [])].sort((left, right) =>
    left.id < right.id ? -1 : left.id > right.id ? 1 : 0,
  );
  for (const edge of edges) {
    const source = visibleId(edge.source),
      target = visibleId(edge.target);
    if (source !== target && moving.has(source) && moving.has(target))
      graph.setEdge(source, target);
  }
  if (graph.edgeCount())
    dagre.layout(graph, {
      customOrder: (ranked, order) => {
        order(ranked);
        const groups = new Map();
        for (const unit of movable) {
          const signature = JSON.stringify(
            options.node_ids?.length
              ? [ranked.node(unit.id).rank]
              : [
                  ranked.node(unit.id).rank,
                  graph.predecessors(unit.id).sort(),
                  graph.successors(unit.id).sort(),
                ],
          );
          const group = groups.get(signature) || [];
          group.push(unit.id);
          groups.set(signature, group);
        }
        /* Equivalent neighbors are interchangeable for crossings. Keep their reading order. */
        for (const ids of groups.values()) {
          const slots = ids.map((id) => ranked.node(id).order).sort((left, right) => left - right);
          ids.forEach((id, index) => {
            ranked.node(id).order = slots[index];
          });
        }
      },
    });
  else {
    const columns = Math.ceil(Math.sqrt(movable.length));
    const width = Math.max(...movable.map((unit) => unit.right - unit.x));
    const height = Math.max(...movable.map((unit) => unit.bottom - unit.y));
    movable.forEach((unit, index) => {
      const node = graph.node(unit.id);
      node.x = (index % columns) * (width + 80) + node.width / 2;
      node.y = Math.floor(index / columns) * (height + 80) + node.height / 2;
    });
  }
  const proposals = movable.map((unit) => {
    const node = graph.node(unit.id);
    return {
      unit,
      x: node.x - node.width / 2,
      y: node.y - node.height / 2,
      width: node.width,
      height: node.height,
    };
  });
  const minX = Math.min(...proposals.map((node) => node.x));
  const minY = Math.min(...proposals.map((node) => node.y));
  const width = Math.max(...proposals.map((node) => node.x + node.width)) - minX;
  const height = Math.max(...proposals.map((node) => node.y + node.height)) - minY;
  if (width > 200000 || height > 200000)
    throw new Error("This layout exceeds canvas bounds. Organize a smaller selection.");
  let originX = Math.max(
    -100000,
    Math.min(Math.min(...movable.map((unit) => unit.x)), 100000 - width),
  );
  let originY = Math.max(
    -100000,
    Math.min(Math.min(...movable.map((unit) => unit.y)), 100000 - height),
  );
  const obstacles = [...units.values()].filter((unit) => !moving.has(unit.id));
  for (let attempt = 0; attempt <= obstacles.length; attempt++) {
    const blocked = obstacles.filter(
      (obstacle) =>
        originX < obstacle.right + 40 &&
        originX + width > obstacle.x - 40 &&
        originY < obstacle.bottom + 40 &&
        originY + height > obstacle.y - 40,
    );
    if (!blocked.length) break;
    if (options.direction === "down")
      originY = Math.max(...blocked.map((unit) => unit.bottom)) + 80;
    else originX = Math.max(...blocked.map((unit) => unit.right)) + 80;
    if (originX + width > 100000 || originY + height > 100000)
      throw new Error(
        "Fixed cards leave insufficient space for this layout. Organize a smaller selection.",
      );
  }
  const positions = [];
  for (const node of proposals) {
    const dx = node.x - minX + originX - node.unit.x;
    const dy = node.y - minY + originY - node.unit.y;
    for (const item of items) {
      if (rootOf(item) !== node.unit.id) continue;
      const x = item.x + dx,
        y = item.y + dy;
      if (
        !Number.isFinite(x) ||
        !Number.isFinite(y) ||
        Math.abs(x) > 100000 ||
        Math.abs(y) > 100000
      )
        throw new Error("This layout exceeds canvas bounds. Organize a smaller selection.");
      if (Math.abs(dx) > 0.001 || Math.abs(dy) > 0.001) positions.push({ id: item.id, x, y });
    }
  }
  return { positions, moved_count: positions.length, skipped_count: skipped };
}
