import { msg } from "@/i18n";
import { type CanvasDocument, type CanvasItem, canvasSelection } from "./canvas";
import {
  canvasReferenceLabel,
  currentVersion,
  generationVersions,
  sameCanvasFile,
  versionFile,
} from "./canvas-creative";
import { workflowOrder } from "./canvas-tasks";
import type { ManagedFile } from "./files";

export function canvasRunSelection(document: CanvasDocument, selected: string[]) {
  const included = canvasSelection(document.items, selected);
  return document.items
    .filter((item) => item.kind === "generation" && included.has(item.id))
    .map((item) => item.id);
}

export function canvasRunScope(document: CanvasDocument, targets: string[]) {
  return {
    targets: document.items.filter((item) => targets.includes(item.id)),
    dependencies: workflowOrder(document, targets).flatMap((id) => {
      const item = document.items.find((item) => item.id === id);
      return item && !targets.includes(id) ? [item] : [];
    }),
  };
}

// These delimiters are also part of saved Chat turns. Keep old turns readable.
export const CANVAS_AGENT_INSTRUCTIONS =
  "Work on these existing Canvas inputs in this Chat. Preserve the originals and do not run upstream steps. Use local tools such as FFmpeg for media editing. Do not call generation models unless explicitly requested. Return Markdown links to each new file using morph-file://workspace/ or morph-file://output/ with a relative path.";
export const CANVAS_REFERENCE_PREFIX =
  "Canvas references (reference inputs only; change these cards only when explicitly requested):\n";

export function canvasAgentPrompt(
  prompt: string,
  selected: ReturnType<typeof canvasSelectionContext>,
) {
  return [prompt, CANVAS_AGENT_INSTRUCTIONS, selected.context, selected.notes]
    .filter(Boolean)
    .join("\n\n");
}

// Servers without workflow_api receive a plain Chat turn without node IDs.
export const CANVAS_GENERATION_END =
  "Return the generated content or files. Keep original reference files unchanged.";

export function canvasSelectionContext(document: CanvasDocument, selected: CanvasItem[]) {
  const included = canvasSelection(
    document.items,
    selected.filter((item) => item.kind === "frame").map((item) => item.id),
  );
  const items = new Map(selected.map((item) => [item.id, item]));
  for (const item of document.items)
    if (included.has(item.id) && !items.has(item.id)) items.set(item.id, item);
  const files: ManagedFile[] = [];
  const text: string[] = [];
  const references: Record<string, unknown>[] = [];
  const taskContext: string[] = [];
  for (const item of items.values()) {
    if (item.kind === "frame") continue;
    const reference: Record<string, unknown> = {
      node_id: item.id,
      kind: item.kind,
      name: canvasReferenceLabel(item),
    };
    let file = item.kind === "file" ? item.file : undefined;
    let content = item.kind === "note" ? item.text : undefined;
    if (item.kind === "generation") {
      const version = currentVersion(document, item);
      if (!version)
        throw new Error(
          msg("canvas.chooseAnAvailableResultForFirst", { 0: canvasReferenceLabel(item) }),
        );
      reference.version_id = version.id;
      reference.file_id = version.file_id;
      file = versionFile(document, version)?.file;
      content = version.text;
      if (version.file_id && !file)
        throw new Error(
          msg("canvas.theSelectedResultForIsUnavailableRestoreIt", {
            0: canvasReferenceLabel(item),
          }),
        );
    } else if (item.kind === "note") {
      // Final text is passed as a note while retaining its generation node ID.
      const owner = document.items.find((node) => node.id === item.id);
      if (owner?.kind === "generation") {
        const versions = generationVersions(document, owner);
        const version =
          versions.find(
            (version) => version.id === owner.final_version && version.text === content,
          ) ?? versions.find((version) => version.text === content);
        if (version) {
          reference.kind = "generation";
          reference.version_id = version.id;
          reference.name = canvasReferenceLabel(owner);
        }
      }
    }
    if (file) {
      reference.file_id ??= item.id;
      if (item.kind === "file") {
        for (const owner of document.items) {
          if (owner.kind !== "generation") continue;
          const version = generationVersions(document, owner).find(
            (version) => version.file_id === item.id,
          );
          if (version) {
            reference.owner_node_id = owner.id;
            reference.version_id = version.id;
            break;
          }
        }
      }
      reference.file = { root: file.root, path: file.path, artifact: file.artifact };
      if (!files.some((existing) => sameCanvasFile(existing, file))) files.push(file);
    }
    if (content?.trim()) {
      text.push(
        `Canvas text ${JSON.stringify({ node_id: item.id, version_id: reference.version_id })}:\n${content}`,
      );
    }
    references.push(reference);
    taskContext.push(content?.trim() || String(reference.name));
  }
  if (!references.length && selected.length)
    throw new Error(msg("canvas.thisSelectionHasNoNotesFilesOrAvailable"));
  return {
    files,
    notes: text.join("\n\n"),
    taskContext: taskContext.join("\n\n"),
    context: references.length
      ? `${CANVAS_REFERENCE_PREFIX}${JSON.stringify(references, null, 2)}`
      : "",
  };
}
