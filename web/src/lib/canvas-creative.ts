import {
  bounds,
  CANVAS_LIMIT,
  type CanvasDocument,
  type CanvasItem,
  canvasFile,
  canvasOutputType,
} from "./canvas";
import type { ManagedFile } from "./files";

export type CanvasGeneration = Extract<CanvasItem, { kind: "generation" }>;
export type CanvasVersion = NonNullable<CanvasGeneration["versions"]>[number];
export type CanvasFileItem = Extract<CanvasItem, { kind: "file" }>;

export function sameCanvasFile(left: ManagedFile, right: ManagedFile): boolean {
  return (
    !!(left.artifact && right.artifact && left.artifact === right.artifact) ||
    (left.root === right.root && left.path === right.path)
  );
}

export function generationVersions(
  document: CanvasDocument,
  node: CanvasGeneration,
): CanvasVersion[] {
  const versions = [...(node.versions ?? [])];
  const known = versions.flatMap((version) => {
    const file = document.items.find((item) => item.id === version.file_id);
    return file?.kind === "file" ? [file.file] : [];
  });
  for (const item of document.items) {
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
): CanvasVersion | undefined {
  const versions = generationVersions(document, node);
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
): CanvasFileItem | undefined {
  const file = document.items.find((item) => item.id === version?.file_id);
  return file?.kind === "file" ? file : undefined;
}

export function canvasBoardItems(document: CanvasDocument): CanvasItem[] {
  const outputs = document.items.flatMap((item) =>
    item.kind === "generation"
      ? generationVersions(document, item).flatMap((version) => {
          const file = versionFile(document, version);
          return file ? [file.file] : [];
        })
      : [],
  );
  const seen: ManagedFile[] = [];
  return document.items.filter((item) => {
    if (item.kind !== "file") return true;
    if (!item.pinned && outputs.some((file) => sameCanvasFile(file, item.file))) return false;
    if (!item.pinned && seen.some((file) => sameCanvasFile(file, item.file))) return false;
    seen.push(item.file);
    return true;
  });
}

export function creativeStep(
  document: CanvasDocument,
  references: string[],
  modality: CanvasGeneration["modality"],
  prompt: string,
): { document: CanvasDocument; id: string } {
  if (document.items.length >= CANVAS_LIMIT)
    throw new Error("Canvas item limit reached. Remove a step or start another board.");
  const inputs = document.items.filter(
    (item) => references.includes(item.id) && item.kind !== "frame",
  );
  const files = inputs.flatMap((item) =>
    item.kind === "file"
      ? [item.file]
      : item.kind === "generation"
        ? [versionFile(document, currentVersion(document, item))?.file].filter((file) => !!file)
        : [],
  );
  if (
    files.filter((file, index) => files.findIndex((other) => sameCanvasFile(file, other)) === index)
      .length > 16
  )
    throw new Error("A creation step can use up to 16 reference files.");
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
        throw new Error(
          "This version's output is no longer on the board. Restore it or choose another version.",
        );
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
  turnId: string,
  prompt: string,
): CanvasDocument {
  const node = document.items.find((item) => item.id === nodeId);
  if (node?.kind !== "generation")
    throw new Error("The creation step was removed during generation.");
  const unique = (node.modality === "text" ? [] : files).filter(
    (file, index) => files.findIndex((other) => sameCanvasFile(file, other)) === index,
  );
  const versions = generationVersions(document, node);
  const count = node.modality === "text" ? 1 : unique.length;
  if (versions.length + count > 300)
    throw new Error(
      "This step reached its 300-version limit. Generated files remain in the conversation; create a new step to continue.",
    );
  const items = [...document.items];
  const added: CanvasVersion[] = [];
  for (const file of unique) {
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
  if (!added.length)
    throw new Error("No matching result was produced. Check the conversation and retry.");
  if (items.length > CANVAS_LIMIT)
    throw new Error(
      "Canvas item limit reached. Generated files remain available in the conversation.",
    );
  const current = added.at(-1) as CanvasVersion;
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
