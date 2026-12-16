import { msg, valueLabel } from "@/i18n";
import {
  bounds,
  CANVAS_ASSET_LIMIT,
  CANVAS_LIMIT,
  type CanvasDocument,
  type CanvasItem,
  canvasFile,
  canvasObjectCount,
  canvasOutputType,
  type Rect,
} from "./canvas";
import { canvasConnectionGeometry } from "./canvas-connections";
import type { ManagedFile } from "./files";

export type CanvasGeneration = Extract<CanvasItem, { kind: "generation" }>;
export type CanvasVersion = NonNullable<CanvasGeneration["versions"]>[number];
export type CanvasFileItem = Extract<CanvasItem, { kind: "file" }>;

export function canvasReferenceLabel(item: CanvasItem): string {
  if (item.title?.trim()) return item.title.trim();
  if (item.kind === "file") return item.file.name;
  if (item.kind === "note")
    return (
      item.text
        .trim()
        .split("\n", 1)[0]
        .replace(/^#{1,6}\s+/, "") || msg("common.note")
    );
  if (item.kind === "generation") return msg("canvas.generation", { 0: valueLabel(item.modality) });
  return msg("common.group");
}

export function canvasInputLabel(item: CanvasItem): string {
  if (item.kind === "generation" && !item.title?.trim() && item.prompt.trim()) {
    return item.prompt.trim().slice(0, 48);
  }
  return canvasReferenceLabel(item);
}

export function sameCanvasFile(left: ManagedFile, right: ManagedFile): boolean {
  return (
    !!(left.artifact && right.artifact && left.artifact === right.artifact) ||
    (left.root === right.root && left.path === right.path)
  );
}

// Build once per board snapshot. A saved output may belong to several
// cards and older documents can identify it solely by provenance.
export function indexCanvasOutputs(document: CanvasDocument) {
  const files = new Map<string, CanvasFileItem>();
  const outputs = new Map<string, CanvasFileItem[]>();
  const owners = new Map<string, Set<string>>();
  for (const node of document.items) {
    if (node.kind !== "generation") continue;
    outputs.set(node.id, []);
    for (const id of node.output_ids ?? []) {
      const parents = owners.get(id) ?? new Set<string>();
      parents.add(node.id);
      owners.set(id, parents);
    }
  }
  for (const item of document.items) {
    if (item.kind !== "file") continue;
    files.set(item.id, item);
    const parents = owners.get(item.id);
    const parent = item.provenance?.parent_id;
    if (parent && !parents?.has(parent)) outputs.get(parent)?.push(item);
    for (const id of parents ?? []) outputs.get(id)?.push(item);
  }
  return { files, outputs };
}

export function generationVersions(
  document: CanvasDocument,
  node: CanvasGeneration,
  index?: ReturnType<typeof indexCanvasOutputs>,
): CanvasVersion[] {
  const versions = [...(node.versions ?? [])];
  const known = versions.flatMap((version) => {
    const file = versionFile(document, version, index);
    return file?.kind === "file" ? [file.file] : [];
  });
  for (const item of index?.outputs.get(node.id) ?? document.items) {
    if (
      item.kind !== "file" ||
      !(item.provenance?.parent_id === node.id || node.output_ids?.includes(item.id)) ||
      known.some((file) => sameCanvasFile(file, item.file))
    )
      continue;
    versions.push({
      id: item.id,
      file_id: item.id,
      prompt: item.provenance?.prompt ?? item.file.generation?.prompt ?? node.prompt,
      turn_id: item.provenance?.turn_id ?? item.file.generation?.turn_id,
      created_at: Math.max(0, item.file.modified_at * 1000),
    });
    known.push(item.file);
  }
  if (node.modality === "text" && node.output_text && !versions.length)
    versions.push({
      id: node.id,
      text: node.output_text,
      prompt: node.prompt,
      created_at: 0,
      turn_id: node.run_turn_id,
    });
  return versions;
}

export function currentVersion(
  document: CanvasDocument,
  node: CanvasGeneration,
  versions = generationVersions(document, node),
): CanvasVersion | undefined {
  return (
    versions.find((version) => version.id === node.active_version) ??
    [...versions]
      .reverse()
      .find((version) => version.file_id && node.output_ids?.includes(version.file_id)) ??
    versions.at(-1)
  );
}

export function versionFile(
  document: CanvasDocument,
  version?: CanvasVersion,
  index?: ReturnType<typeof indexCanvasOutputs>,
): CanvasFileItem | undefined {
  if (!version?.file_id) return;
  if (index) return index.files.get(version.file_id);
  const file = document.items.find((item) => item.id === version?.file_id);
  return file?.kind === "file" ? file : undefined;
}

export function canvasBoardItems(document: CanvasDocument): CanvasItem[] {
  const generators = new Set(
    document.items.filter((item) => item.kind === "generation").map((item) => item.id),
  );
  const outputs = new Set(
    document.items.flatMap((item) =>
      item.kind === "generation"
        ? [
            ...(item.output_ids ?? []),
            ...(item.versions ?? []).flatMap((version) => version.file_id ?? []),
          ]
        : [],
    ),
  );
  const outputPaths = new Set<string>(),
    outputAssets = new Set<string>();
  for (const item of document.items)
    if (
      item.kind === "file" &&
      (outputs.has(item.id) || generators.has(item.provenance?.parent_id ?? ""))
    ) {
      outputPaths.add(JSON.stringify([item.file.root, item.file.path]));
      if (item.file.artifact) outputAssets.add(item.file.artifact);
    }
  const seenPaths = new Set<string>(),
    seenAssets = new Set<string>();
  return document.items.filter((item) => {
    if (item.kind !== "file") return true;
    const path = JSON.stringify([item.file.root, item.file.path]);
    if (
      !item.pinned &&
      (outputPaths.has(path) || (item.file.artifact && outputAssets.has(item.file.artifact)))
    )
      return false;
    if (
      !item.pinned &&
      (seenPaths.has(path) || (item.file.artifact && seenAssets.has(item.file.artifact)))
    )
      return false;
    seenPaths.add(path);
    if (item.file.artifact) seenAssets.add(item.file.artifact);
    return true;
  });
}

export function canvasReferenceCard(
  document: CanvasDocument,
  id: string,
  displayed = canvasBoardItems(document),
) {
  const direct = displayed.find((item) => item.id === id);
  if (direct) return direct;
  const index = indexCanvasOutputs(document);
  return displayed.find(
    (item) =>
      item.kind === "generation" &&
      generationVersions(document, item, index).some((version) => version.file_id === id),
  );
}

export function canvasLayoutConnections(
  document: CanvasDocument,
  displayed: (CanvasItem & Rect)[],
) {
  const visible = new Map(displayed.map((item) => [item.id, item]));
  const owners = new Map<string, string>();
  if (document.edges?.some((edge) => !visible.has(edge.source))) {
    const index = indexCanvasOutputs(document);
    for (const node of document.items) {
      if (node.kind !== "generation") continue;
      for (const version of generationVersions(document, node, index)) {
        if (version.file_id) owners.set(version.file_id, node.id);
      }
    }
  }
  const connections = (document.edges ?? []).flatMap((edge) => {
    const source = visible.get(edge.source) ?? visible.get(owners.get(edge.source) ?? "");
    const target = visible.get(edge.target);
    return source && target
      ? [
          {
            id: edge.id,
            source,
            target,
            ...canvasConnectionGeometry(source, target),
          },
        ]
      : [];
  });
  const ports = new Map<
    string,
    { index: number; endpoint: "source" | "target"; order: number }[]
  >();
  connections.forEach((edge, index) => {
    for (const endpoint of ["source", "target"] as const) {
      const side = endpoint === "source" ? edge.sourceSide : edge.targetSide;
      const node = edge[endpoint];
      const opposite = edge[endpoint === "source" ? "target" : "source"];
      const key = `${node.id}:${side}`;
      const group = ports.get(key) ?? [];
      group.push({
        index,
        endpoint,
        order:
          side === "left" || side === "right"
            ? opposite.y + opposite.height / 2
            : opposite.x + opposite.width / 2,
      });
      ports.set(key, group);
    }
  });
  const offsets = connections.map(() => ({ source: 0.5, target: 0.5 }));
  for (const group of ports.values()) {
    group.sort(
      (left, right) =>
        left.order - right.order ||
        connections[left.index].id.localeCompare(connections[right.index].id),
    );
    group.forEach((port, index) => {
      offsets[port.index][port.endpoint] = (index + 1) / (group.length + 1);
    });
  }
  return connections.map((edge, index) => ({
    ...edge,
    ...canvasConnectionGeometry(
      edge.source,
      edge.target,
      offsets[index].source,
      offsets[index].target,
    ),
  }));
}

export function creativeStep(
  document: CanvasDocument,
  references: string[],
  modality: CanvasGeneration["modality"],
  prompt: string,
): { document: CanvasDocument; id: string } {
  if (canvasObjectCount(document.items) >= CANVAS_LIMIT)
    throw new Error(msg("canvas.canvasItemLimitReachedRemoveAStepOr"));
  const inputs = document.items.filter(
    (item) => references.includes(item.id) && item.kind !== "frame",
  );
  const capacity = modality === "video" ? 50 : 16;
  const files = inputs.flatMap((item) =>
    item.kind === "file"
      ? [item.file]
      : item.kind === "generation"
        ? [versionFile(document, currentVersion(document, item))?.file].filter((file) => !!file)
        : [],
  );
  if (
    files.filter((file, index) => files.findIndex((other) => sameCanvasFile(file, other)) === index)
      .length > capacity
  )
    throw new Error(msg("canvas.aCreationStepCanUseUpToReference", { 0: capacity }));
  const rect = bounds(canvasBoardItems(document));
  const id = crypto.randomUUID();
  const node: CanvasGeneration = {
    id,
    kind: "generation",
    modality,
    prompt,
    status: "idle",
    x: Math.min(99_600, rect ? rect.x + rect.width + 64 : 0),
    y: rect?.y ?? 0,
    width: 360,
    height: 440,
  };
  return {
    id,
    document: {
      ...document,
      items: [...document.items, node],
      edges: [
        ...(document.edges ?? []),
        ...inputs.map((item) => ({
          id: crypto.randomUUID(),
          source: item.id,
          target: id,
          type: canvasOutputType(item),
        })),
      ],
    },
  };
}

export function chooseVersion(
  document: CanvasDocument,
  nodeId: string,
  versionId: string,
  finalize = false,
): CanvasDocument {
  return {
    ...document,
    items: document.items.map((item) => {
      if (item.id !== nodeId || item.kind !== "generation") return item;
      const versions = generationVersions(document, item);
      const version = versions.find((version) => version.id === versionId);
      if (!version || (version.file_id && !versionFile(document, version)))
        throw new Error(msg("canvas.thisVersionSOutputIsNoLongerOn"));
      return {
        ...item,
        versions,
        active_version: version.id,
        output_ids: version.file_id ? [version.file_id] : [],
        output_text: version.text ?? "",
        ...(finalize ? { final_version: version.id } : {}),
      };
    }),
  };
}

export function recordVersions(
  document: CanvasDocument,
  nodeId: string,
  files: ManagedFile[],
  text: string,
  turnId: string | undefined,
  prompt: string,
  preferredArtifact?: string,
): CanvasDocument {
  const node = document.items.find((item) => item.id === nodeId);
  if (node?.kind !== "generation")
    throw new Error(msg("canvas.theCreationStepWasRemovedDuringGeneration"));
  const unique = (node.modality === "text" ? [] : files).filter(
    (file, index) => files.findIndex((other) => sameCanvasFile(file, other)) === index,
  );
  const versions = generationVersions(document, node);
  const count = node.modality === "text" ? 1 : unique.length;
  if (versions.length + count > 300)
    throw new Error(msg("canvas.thisStepReachedIts300VersionLimitGenerated"));
  const items = [...document.items];
  const added: CanvasVersion[] = [];
  for (const file of [...unique].reverse()) {
    let item = items.find((item) => item.kind === "file" && sameCanvasFile(item.file, file));
    if (!item) {
      item = {
        id: crypto.randomUUID(),
        kind: "file",
        file: canvasFile(file),
        provenance: { parent_id: nodeId, turn_id: turnId, prompt },
        x: node.x,
        y: node.y,
        width: 280,
        height: 240,
      };
      items.push(item);
    }
    if (node.modality !== "text")
      added.push({
        id: crypto.randomUUID(),
        file_id: item.id,
        prompt,
        turn_id: turnId,
        created_at: Date.now(),
        settings: node.settings,
      });
  }
  if (node.modality === "text")
    added.push({
      id: crypto.randomUUID(),
      text: text.slice(0, 80_000),
      prompt,
      turn_id: turnId,
      created_at: Date.now(),
    });
  if (!added.length) throw new Error(msg("canvas.noMatchingResultWasProducedCheckTheConversation"));
  if (items.filter((item) => item.kind === "file").length > CANVAS_ASSET_LIMIT)
    throw new Error(msg("canvas.canvasItemLimitReachedGeneratedFilesRemainAvailable"));
  /* Artifact pages arrive newest first; an explicit choice takes precedence. */
  const preferred = preferredArtifact
    ? unique.find((file) => file.artifact === preferredArtifact)
    : undefined;
  const preferredItem = preferred
    ? items.find((item) => item.kind === "file" && sameCanvasFile(item.file, preferred))
    : undefined;
  const current =
    added.find((version) => version.file_id === preferredItem?.id) ??
    (added.at(-1) as CanvasVersion);
  return {
    ...document,
    items: items.map((item) =>
      item.id === nodeId && item.kind === "generation"
        ? {
            ...item,
            versions: [...versions, ...added],
            active_version: current.id,
            output_ids: current.file_id ? [current.file_id] : [],
            output_text: current.text ?? "",
          }
        : item,
    ),
  };
}
