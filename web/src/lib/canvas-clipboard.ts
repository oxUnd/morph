import { z } from "zod";
import { msg } from "@/i18n";
import {
  bounds,
  type CanvasDocument,
  type CanvasItem,
  canvasSchema,
  canvasSelection,
  type Point,
} from "./canvas";
import {
  canvasBoardItems,
  canvasReferenceLabel,
  currentVersion,
  generationVersions,
  versionFile,
} from "./canvas-creative";
import { remapSources } from "./canvas-follow";
import type { ManagedFile } from "./files";

export const CANVAS_CLIPBOARD_TYPE = "application/x-morph-canvas+json";
const LIMIT = 8 * 1024 * 1024;
const fragmentSchema = z.object({
  format: z.literal("morph.canvas.clipboard"),
  version: z.literal(1),
  origin: z.string().max(2000),
  session: z.string().min(1).max(200),
  document: canvasSchema,
  selected: z.array(z.string().max(200)).min(1).max(300),
  references: z.number().int().nonnegative(),
  sources: z.record(z.string(), z.string().min(1).max(200)).default({}),
});
export type CanvasFragment = z.infer<typeof fragmentSchema>;

export function canvasFragment(
  document: CanvasDocument,
  selected: string[],
  session: string,
  origin: string,
  upstream = false,
): CanvasFragment {
  let included = canvasSelection(document.items, selected);
  if (upstream) {
    for (let pass = 0; pass < document.items.length; pass++) {
      const size = included.size;
      for (const edge of document.edges ?? [])
        if (included.has(edge.target)) included.add(edge.source);
      included = canvasSelection(document.items, [...included]);
      if (included.size === size) break;
    }
  }
  const chosen = canvasBoardItems(document).filter((item) => included.has(item.id));
  if (!chosen.length) throw new Error(msg("canvas.selectAtLeastOneCardToCopy"));
  const area = bounds(chosen);
  if (!area) throw new Error(msg("canvas.selectAtLeastOneCardToCopy"));
  const items = new Map(
    document.items
      .filter((item) => included.has(item.id))
      .map((item) => [item.id, structuredClone(item)]),
  );
  const sourceMap = new Map<string, string[]>();
  const fileSources = new Map<string, string>();
  let references = 0;
  for (const edge of document.edges ?? []) {
    if (!included.has(edge.target) || included.has(edge.source) || sourceMap.has(edge.source))
      continue;
    const source = document.items.find((item) => item.id === edge.source);
    if (!source) throw new Error(msg("canvas.aRequiredReferenceIsMissing"));
    let snapshots: CanvasItem[];
    if (source.kind === "generation") {
      const version = currentVersion(document, source);
      const file = versionFile(document, version);
      if (file) snapshots = [structuredClone(file)];
      else if (version?.text !== undefined || source.output_text !== undefined) {
        const text = version?.text ?? source.output_text ?? "";
        snapshots = [];
        for (let offset = 0; offset < Math.max(1, text.length); ) {
          let end = Math.min(offset + 20_000, text.length);
          const last = text.charCodeAt(end - 1);
          if (end < text.length && last >= 0xd800 && last <= 0xdbff) end--;
          snapshots.push({
            id: crypto.randomUUID(),
            kind: "note",
            text: text.slice(offset, end),
            x: 0,
            y: 0,
            width: 280,
            height: 220,
          });
          if (end === text.length) break;
          offset = end;
        }
      } else
        throw new Error(
          `“${canvasReferenceLabel(source)}” has no result. Use Copy with upstream workflow.`,
        );
    } else snapshots = [structuredClone(source)];
    const snapshotIds: string[] = [];
    for (const original of snapshots) {
      const snapshot = {
        ...original,
        id: crypto.randomUUID(),
        title: canvasReferenceLabel(source),
        group: undefined,
        x: Math.max(-100_000, area.x - original.width - 64),
        y: Math.min(100_000, area.y + references * 260),
        ...(original.kind === "file" ? { pinned: true, provenance: undefined } : {}),
      };
      snapshotIds.push(snapshot.id);
      if (original.kind === "file") fileSources.set(snapshot.id, original.id);
      items.set(snapshot.id, snapshot);
      references++;
    }
    sourceMap.set(source.id, snapshotIds);
  }
  for (const item of [...items.values()]) {
    if (item.kind !== "generation") continue;
    const versions = generationVersions(document, item);
    item.versions = structuredClone(versions);
    for (const id of [
      ...(item.output_ids ?? []),
      ...versions.flatMap((version) => version.file_id ?? []),
    ]) {
      const file = document.items.find((entry) => entry.id === id);
      if (file?.kind === "file" && !items.has(id))
        items.set(id, { ...structuredClone(file), x: item.x, y: item.y });
    }
  }
  const ids = new Set(items.keys());
  const copied = [...items.values()].map((item) => ({
    ...item,
    group: item.group && ids.has(item.group) ? item.group : undefined,
    ...(item.kind === "generation"
      ? {
          settings: remapSources(item.settings, (id) => sourceMap.get(id)?.[0]),
          status: item.status === "running" ? "stale" : item.status,
          run_turn_id: undefined,
          fingerprint: undefined,
          error: undefined,
        }
      : {}),
  }));
  const edges = (document.edges ?? [])
    .filter(
      (edge) =>
        included.has(edge.target) && (included.has(edge.source) || sourceMap.has(edge.source)),
    )
    .flatMap((edge) =>
      (sourceMap.get(edge.source) ?? [edge.source]).map((source) => ({
        ...edge,
        id: crypto.randomUUID(),
        source,
      })),
    );
  return fragmentSchema.parse({
    format: "morph.canvas.clipboard",
    version: 1,
    origin,
    session,
    selected: chosen.map((item) => item.id),
    references,
    sources: Object.fromEntries(fileSources),
    document: { format: "morph.canvas", version: 1, items: copied, edges },
  });
}

export function clipboardFormats(fragment: CanvasFragment): Record<string, string> {
  const json = JSON.stringify(fragment);
  if (new TextEncoder().encode(json).byteLength > LIMIT)
    throw new Error(msg("canvas.thisSelectionExceedsThe8MiBClipboardLimit"));
  const text = canvasBoardItems(fragment.document)
    .map((item) =>
      item.kind === "note"
        ? item.text
        : item.kind === "generation"
          ? (currentVersion(fragment.document, item)?.text ?? item.output_text ?? item.prompt)
          : canvasReferenceLabel(item),
    )
    .join("\n\n");
  const escaped = text.replace(
    /[&<>]/g,
    (character) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;" })[character] ?? character,
  );
  return {
    [CANVAS_CLIPBOARD_TYPE]: json,
    "text/plain": text,
    "text/html": `<pre data-morph-canvas="${encodeURIComponent(json)}">${escaped}</pre>`,
  };
}

export function readCanvasFragment(data: Pick<DataTransfer, "getData">): CanvasFragment | null {
  let value = data.getData(CANVAS_CLIPBOARD_TYPE);
  if (!value) {
    const html = data.getData("text/html");
    if (html.length > LIMIT * 4) throw new Error(msg("canvas.clipboardContentIsTooLarge"));
    const match = /data-morph-canvas="([^"]+)"/.exec(html);
    if (!match) return null;
    value = decodeURIComponent(match[1]);
  }
  if (new TextEncoder().encode(value).byteLength > LIMIT)
    throw new Error(msg("canvas.clipboardContentIsTooLarge"));
  return fragmentSchema.parse(JSON.parse(value));
}

export function pasteCanvasFragment(
  current: CanvasDocument,
  fragment: CanvasFragment,
  point: Point,
  files: Record<string, ManagedFile>,
) {
  const ids = new Map(fragment.document.items.map((item) => [item.id, crypto.randomUUID()]));
  const visible = canvasBoardItems(fragment.document);
  const area = bounds(visible);
  if (!area) throw new Error(msg("canvas.clipboardHasNoVisibleCards"));
  const minX = Math.min(...fragment.document.items.map((item) => item.x));
  const maxX = Math.max(...fragment.document.items.map((item) => item.x));
  const minY = Math.min(...fragment.document.items.map((item) => item.y));
  const maxY = Math.max(...fragment.document.items.map((item) => item.y));
  const dx = Math.max(-100_000 - minX, Math.min(100_000 - maxX, point.x - area.x));
  const dy = Math.max(-100_000 - minY, Math.min(100_000 - maxY, point.y - area.y));
  const items = fragment.document.items.map((item): CanvasItem => {
    const base = {
      ...item,
      id: ids.get(item.id) ?? crypto.randomUUID(),
      x: item.x + dx,
      y: item.y + dy,
      group: item.group ? ids.get(item.group) : undefined,
      provenance: item.provenance
        ? {
            ...item.provenance,
            parent_id: ids.get(item.provenance.parent_id ?? ""),
            turn_id: undefined,
          }
        : undefined,
    };
    if (base.kind === "file") {
      const file = files[item.id];
      if (file?.type !== "file") throw new Error(msg("canvas.aCopiedMediaFileIsUnavailable"));
      return { ...base, file: { ...file, type: "file" } };
    }
    if (base.kind !== "generation") return base;
    const versions = new Map(base.versions?.map((version) => [version.id, crypto.randomUUID()]));
    return {
      ...base,
      run_turn_id: undefined,
      fingerprint: undefined,
      status: base.status === "running" ? "stale" : base.status,
      settings: remapSources(base.settings, (id) => ids.get(id)),
      output_ids: base.output_ids?.flatMap((id) => ids.get(id) ?? []),
      versions: base.versions?.map((version) => ({
        ...version,
        id: versions.get(version.id) ?? crypto.randomUUID(),
        file_id: version.file_id ? ids.get(version.file_id) : undefined,
        turn_id: undefined,
      })),
      active_version: versions.get(base.active_version ?? ""),
      final_version: versions.get(base.final_version ?? ""),
    };
  });
  const document = canvasSchema.parse({
    ...current,
    items: [...current.items, ...items],
    edges: [
      ...(current.edges ?? []),
      ...(fragment.document.edges ?? []).map((edge) => ({
        ...edge,
        id: crypto.randomUUID(),
        source: ids.get(edge.source),
        target: ids.get(edge.target),
      })),
    ],
  });
  return { document, selected: fragment.selected.flatMap((id) => ids.get(id) ?? []) };
}

export async function writeCanvasClipboard(fragment: CanvasFragment) {
  if (!navigator.clipboard?.write || typeof ClipboardItem === "undefined")
    throw new Error(msg("canvas.clipboardAccessIsUnavailableFocusTheCanvasAnd"));
  const formats = clipboardFormats(fragment);
  await navigator.clipboard
    .write([
      new ClipboardItem({
        "text/plain": new Blob([formats["text/plain"]], { type: "text/plain" }),
        "text/html": new Blob([formats["text/html"]], { type: "text/html" }),
      }),
    ])
    .catch(() => {
      throw new Error(msg("canvas.clipboardAccessIsUnavailableFocusTheCanvasAnd"));
    });
}

export async function readCanvasClipboard(): Promise<CanvasFragment | null> {
  if (!navigator.clipboard?.read) throw new Error(msg("canvas.focusTheCanvasAndUseCmdCtrlV"));
  const entries = await navigator.clipboard.read().catch(() => {
    throw new Error(msg("canvas.clipboardAccessWasDeclinedFocusTheCanvasAnd"));
  });
  for (const item of entries) {
    for (const type of [CANVAS_CLIPBOARD_TYPE, "text/html"]) {
      if (!item.types.includes(type)) continue;
      const blob = await item.getType(type);
      if (blob.size > LIMIT * 4) throw new Error(msg("canvas.clipboardContentIsTooLarge"));
      const value = await blob.text();
      const fragment = readCanvasFragment({
        getData: (requested) => (requested === type ? value : ""),
      });
      if (fragment) return fragment;
    }
  }
  return null;
}
