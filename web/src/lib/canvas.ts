import { z } from "zod";
import type { ManagedFile } from "./files";

export const CANVAS_LIMIT = 300;
export const CANVAS_ASSET_LIMIT = 3000;
export const CANVAS_TOTAL_LIMIT = CANVAS_LIMIT + CANVAS_ASSET_LIMIT;
export const CANVAS_CARD_HEADER_HEIGHT = 32;
export const CANVAS_CARD_TITLE_SIZE = 12;
export const CANVAS_FORMAT = "morph.canvas";

const coordinate = z.number().finite().min(-100_000).max(100_000);
const editRegionSchema = z
  .object({
    x: z.number().min(0).max(100),
    y: z.number().min(0).max(100),
    width: z.number().min(0.001).max(100),
    height: z.number().min(0.001).max(100),
  })
  .strict()
  .refine((region) => region.x + region.width <= 100 && region.y + region.height <= 100);
export const fileSchema = z.object({
  root: z.enum(["workspace", "output"]),
  path: z.string().max(4096),
  artifact: z.string().max(200).optional(),
  name: z.string().max(4096),
  type: z.literal("file"),
  mime: z.string().max(200),
  size_bytes: z.number().nonnegative(),
  modified_at: z.number(),
  version: z.string().optional(),
  generation: z
    .object({
      prompt: z.string().max(20_000).optional(),
      tool: z.string().optional(),
      turn_id: z.string().optional(),
      parameters: z.record(z.string(), z.unknown()).optional(),
    })
    .optional(),
});
const geometry = {
  id: z.string().min(1).max(200),
  x: coordinate,
  y: coordinate,
  width: z.number().min(160).max(2400),
  height: z.number().min(120).max(2400),
  group: z.string().max(200).optional(),
  title: z.string().max(200).optional(),
  locked: z.boolean().optional(),
  provenance: z
    .object({
      parent_id: z.string().optional(),
      turn_id: z.string().optional(),
      parameters: z.record(z.string(), z.unknown()).optional(),
      prompt: z.string().max(20_000).optional(),
    })
    .optional(),
};
const itemSchema = z.discriminatedUnion("kind", [
  z.object({ ...geometry, kind: z.literal("note"), text: z.string().max(20_000) }),
  z.object({
    ...geometry,
    kind: z.literal("file"),
    file: fileSchema,
    pinned: z.boolean().optional(),
  }),
  z.object({
    ...geometry,
    kind: z.literal("frame"),
    title: z.string().max(200),
    collapsed: z.boolean().optional(),
    arrangement: z.enum(["row", "column", "grid", "storyboard"]).optional(),
    columns: z.number().int().min(1).max(12).optional(),
  }),
  z.object({
    ...geometry,
    kind: z.literal("generation"),
    modality: z.enum(["text", "image", "video", "audio"]),
    prompt: z.string().max(20_000),
    settings: z
      .object({
        size: z.string().max(80).optional(),
        duration_source: z.string().max(205).optional(),
        ratio_source: z.string().max(205).optional(),
        ratio: z.string().max(16).optional(),
        start_time: z.number().min(0).max(86400).optional(),
        duration: z.number().min(1).max(360).optional(),
        model: z.string().max(127).optional(),
        model_key: z
          .string()
          .max(63)
          .regex(/^(?:[A-Za-z][A-Za-z0-9_-]*)?$/)
          .optional(),
        style: z.string().max(2000).optional(),
        count: z.number().int().min(1).max(8).optional(),
        seed: z.number().int().min(0).max(2147483647).optional(),
        operation: z
          .enum([
            "generate",
            "inpaint",
            "expand",
            "remove_background",
            "crop",
            "depth",
            "agent",
            "extract_audio",
            "replace_audio",
            "mix_audio",
            "add_audio",
            "trim_video",
            "convert_video",
            "merge_video",
            "extract_frame",
          ])
          .optional(),
        region: z
          .object({
            x: z.number().min(0).max(100),
            y: z.number().min(0).max(100),
            width: z.number().min(0.001).max(100),
            height: z.number().min(0.001).max(100),
          })
          .refine(
            (region) => region.x + region.width <= 100.001 && region.y + region.height <= 100.001,
          )
          .optional(),
        source_width: z.number().int().positive().max(65536).optional(),
        source_height: z.number().int().positive().max(65536).optional(),
        source_sha256: z
          .string()
          .regex(/^[0-9a-f]{64}$/)
          .optional(),
        edits: z
          .array(
            z
              .object({
                id: z.string().regex(/^[1-8]$/),
                region: editRegionSchema,
                label: z
                  .string()
                  .max(2000)
                  .refine((label) => label.trim().length > 0),
              })
              .strict(),
          )
          .min(1)
          .max(8)
          .refine((edits) => edits.every((edit, index) => edit.id === String(index + 1)))
          .optional(),
      })
      .superRefine((settings, context) => {
        if (
          settings.edits &&
          (settings.operation !== "inpaint" ||
            settings.region ||
            !settings.source_width ||
            !settings.source_height ||
            !settings.source_sha256 ||
            (settings.count !== undefined && settings.count !== 1))
        )
          context.addIssue({
            code: "custom",
            message: "Numbered edits need one pinned source and one inpaint result without a mask.",
          });
      })
      .optional(),
    status: z.enum(["idle", "running", "completed", "failed", "cancelled", "stale"]).optional(),
    run_turn_id: z.string().optional(),
    fingerprint: z.string().max(64).optional(),
    output_ids: z.array(z.string()).max(300).optional(),
    output_text: z.string().max(80_000).optional(),
    versions: z
      .array(
        z.object({
          id: z.string().min(1).max(200),
          file_id: z.string().min(1).max(200).optional(),
          text: z.string().max(80_000).optional(),
          prompt: z.string().max(20_000),
          turn_id: z.string().max(200).optional(),
          created_at: z.number().finite().min(0).max(1e18),
          settings: z.record(z.string(), z.unknown()).optional(),
        }),
      )
      .max(300)
      .default([]),
    active_version: z.string().max(200).optional(),
    final_version: z.string().max(200).optional(),
    error: z.string().max(2000).optional(),
  }),
]);
export const canvasSchema = z
  .object({
    format: z.literal(CANVAS_FORMAT),
    version: z.literal(1),
    items: z.array(itemSchema).max(CANVAS_TOTAL_LIMIT),
    edges: z
      .array(
        z.object({
          id: z.string().min(1).max(200),
          source: z.string().max(200),
          target: z.string().max(200),
          type: z.enum(["text", "image", "video", "audio", "file"]).optional(),
          role: z
            .enum([
              "reference",
              "style",
              "composition",
              "subject",
              "mask",
              "first_frame",
              "last_frame",
            ])
            .optional(),
          strength: z.number().min(0).max(1).optional(),
        }),
      )
      .max(900)
      .optional(),
    settings: z
      .object({ snap: z.boolean().optional(), autoCollect: z.boolean().optional() })
      .optional(),
  })
  .refine(
    (document) => new TextEncoder().encode(JSON.stringify(document)).byteLength <= 8 * 1024 * 1024,
    "Canvas layouts are limited to 8 MiB. Shorten notes or remove some items.",
  )
  .superRefine((document, context) => {
    if (
      canvasObjectCount(document.items) > CANVAS_LIMIT ||
      document.items.filter((item) => item.kind === "file").length > CANVAS_ASSET_LIMIT
    )
      context.addIssue({
        code: "custom",
        message: "A board supports 300 placed objects and 3000 retained assets.",
      });
    const items = new Map(document.items.map((item) => [item.id, item]));
    for (const item of document.items) {
      if (item.kind !== "generation") continue;
      if (item.settings?.edits && item.modality !== "image")
        context.addIssue({ code: "custom", message: "Numbered regions edit images only." });
      const ids = new Set(item.versions?.map((version) => version.id));
      if (
        ids.size !== (item.versions?.length ?? 0) ||
        (item.active_version && !ids.has(item.active_version)) ||
        (item.final_version && !ids.has(item.final_version)) ||
        item.versions?.some(
          (version) =>
            (!version.file_id && version.text === undefined) ||
            (version.file_id && version.text !== undefined),
        )
      )
        context.addIssue({
          code: "custom",
          message:
            "Versions need unique IDs, one file or text result, and valid current/final choices.",
        });
    }
    if (items.size !== document.items.length)
      context.addIssue({ code: "custom", message: "Canvas item IDs must be unique." });
    const connections = new Set<string>();
    const connectionIds = new Set<string>();
    for (const edge of document.edges ?? []) {
      if (connectionIds.has(edge.id))
        context.addIssue({ code: "custom", message: "Canvas connection IDs must be unique." });
      connectionIds.add(edge.id);
      const key = JSON.stringify([edge.source, edge.target]);
      const target = items.get(edge.target);
      if (edge.role === "mask" && target?.kind === "generation" && target.settings?.edits)
        context.addIssue({ code: "custom", message: "Numbered regions do not use a pixel mask." });
      if (
        !items.has(edge.source) ||
        items.get(edge.source)?.kind === "frame" ||
        items.get(edge.target)?.kind !== "generation" ||
        (edge.type !== undefined && edge.type !== canvasOutputType(items.get(edge.source))) ||
        edge.source === edge.target ||
        connections.has(key)
      )
        context.addIssue({
          code: "custom",
          message: "Connect distinct existing inputs to a generation node once.",
        });
      connections.add(key);
    }
    const visited = new Set<string>();
    const active = new Set<string>();
    function visit(id: string): boolean {
      if (active.has(id)) return false;
      if (visited.has(id)) return true;
      active.add(id);
      const children = (document.edges ?? [])
        .filter((edge) => edge.source === id)
        .map((edge) => edge.target);
      for (const child of children) if (!visit(child)) return false;
      active.delete(id);
      visited.add(id);
      return true;
    }
    if (document.items.some((item) => !visit(item.id)))
      context.addIssue({ code: "custom", message: "Workflow connections cannot form a cycle." });
    for (const item of document.items) {
      const ancestors = new Set([item.id]);
      let parent = item.group;
      while (parent) {
        if (ancestors.has(parent) || items.get(parent)?.kind !== "frame") {
          context.addIssue({
            code: "custom",
            message: "Groups must refer to frames without circular nesting.",
          });
          break;
        }
        ancestors.add(parent);
        parent = items.get(parent)?.group;
      }
    }
  });
export type CanvasDocument = z.input<typeof canvasSchema>;
export type CanvasItem = CanvasDocument["items"][number];
export function canvasObjectCount(items: CanvasItem[]): number {
  const outputs = new Set(
    items.flatMap((item) =>
      item.kind === "generation"
        ? [
            ...(item.output_ids ?? []),
            ...(item.versions ?? []).flatMap((version) =>
              version.file_id ? [version.file_id] : [],
            ),
          ]
        : [],
    ),
  );
  const nodes = new Set(items.filter((item) => item.kind === "generation").map((item) => item.id));
  return items.filter(
    (item) =>
      item.kind !== "file" ||
      item.pinned ||
      (!outputs.has(item.id) && !nodes.has(item.provenance?.parent_id ?? "")),
  ).length;
}
export function canvasOutputType(
  item: CanvasItem | undefined,
): "text" | "image" | "video" | "audio" | "file" {
  if (item?.kind === "generation") return item.modality;
  if (item?.kind === "note") return "text";
  if (item?.kind === "file") {
    const type = item.file.mime.split("/")[0];
    if (type === "image" || type === "video" || type === "audio") return type;
  }
  return "file";
}
export function canvasSelection(items: CanvasItem[], selected: string[]): Set<string> {
  const included = new Set(selected);
  for (let pass = 0; pass < items.length; pass++) {
    const size = included.size;
    for (const item of items) if (item.group && included.has(item.group)) included.add(item.id);
    if (size === included.size) break;
  }
  return included;
}
export interface CanvasRecord {
  id: string;
  meta: unknown;
  updated_at: number;
  revision?: string;
}
export interface CanvasMember {
  user_id: string;
  username: string;
  role: "viewer" | "editor";
}
export interface CanvasComment {
  id: string;
  item_id: string;
  text: string;
  author: string;
  created_at: number;
}
export interface CanvasResponse {
  seq?: number;
  operation_api?: boolean;
  nodes: CanvasRecord[];
  role?: "owner" | "editor" | "viewer";
  owner_id?: string;
  members?: CanvasMember[];
  comments?: CanvasComment[];
  workflow_api?: boolean;
}
export interface Point {
  x: number;
  y: number;
}
export interface Viewport extends Point {
  zoom: number;
}
export interface Rect extends Point {
  width: number;
  height: number;
}

export function emptyCanvas(): CanvasDocument {
  return { format: CANVAS_FORMAT, version: 1, items: [] };
}

export function isCanvasRecord(record: CanvasRecord): boolean {
  return (
    typeof record.meta === "object" &&
    record.meta !== null &&
    "format" in record.meta &&
    record.meta.format === CANVAS_FORMAT
  );
}

export function canvasFile(file: ManagedFile): z.infer<typeof fileSchema> {
  return fileSchema.parse(file);
}

export function bounds(items: Rect[]): Rect | null {
  if (!items.length) return null;
  const x = Math.min(...items.map((item) => item.x));
  const y = Math.min(...items.map((item) => item.y));
  return {
    x,
    y,
    width: Math.max(...items.map((item) => item.x + item.width)) - x,
    height: Math.max(...items.map((item) => item.y + item.height)) - y,
  };
}

export function intersects(left: Rect, right: Rect): boolean {
  return (
    left.x <= right.x + right.width &&
    left.x + left.width >= right.x &&
    left.y <= right.y + right.height &&
    left.y + left.height >= right.y
  );
}

export function toCanvas(point: Point, view: Viewport): Point {
  return { x: (point.x - view.x) / view.zoom, y: (point.y - view.y) / view.zoom };
}

export const CANVAS_ZOOM_MIN = 0.15;
export const CANVAS_ZOOM_MAX = 3;

export function zoomAt(view: Viewport, zoom: number, point: Point): Viewport {
  const next = Math.max(CANVAS_ZOOM_MIN, Math.min(CANVAS_ZOOM_MAX, zoom));
  const anchor = toCanvas(point, view);
  return { zoom: next, x: point.x - anchor.x * next, y: point.y - anchor.y * next };
}

type PaneSize = Pick<Rect, "width" | "height">;

export function fitCanvas(items: Rect[], size: PaneSize, maxZoom = 1.5): Viewport {
  const rect = bounds(items);
  if (!rect) return { x: 48, y: 48, zoom: 1 };
  const zoom = Math.max(
    CANVAS_ZOOM_MIN,
    Math.min(maxZoom, (size.width - 96) / rect.width, (size.height - 96) / rect.height),
  );
  return {
    zoom,
    x: (size.width - rect.width * zoom) / 2 - rect.x * zoom,
    y: (size.height - rect.height * zoom) / 2 - rect.y * zoom,
  };
}

// Move only the axes where the target is clipped. For oversized cards keep
// the title and leading edge accessible without zooming out.
export function revealCanvasRect(view: Viewport, rect: Rect, size: PaneSize): Viewport {
  function shift(start: number, length: number, available: number) {
    const end = start + length;
    if (start >= 0 && end <= available) return 0;
    const padding = Math.min(16, Math.max(0, (available - length) / 2));
    if (length > available || start < 0) return padding - start;
    return available - padding - end;
  }
  const dx = shift(view.x + rect.x * view.zoom, rect.width * view.zoom, size.width);
  const dy = shift(view.y + rect.y * view.zoom, rect.height * view.zoom, size.height);
  return dx || dy ? { ...view, x: view.x + dx, y: view.y + dy } : view;
}

export function containCanvas(view: Viewport, items: Rect[], size: PaneSize): Viewport {
  const rect = bounds(items);
  if (!rect) return view;
  if (rect.width * view.zoom <= size.width && rect.height * view.zoom <= size.height)
    return revealCanvasRect(view, rect, size);
  return fitCanvas(items, size, view.zoom);
}

export function arrangeItems(items: CanvasItem[]): CanvasItem[] {
  const origin = bounds(items);
  const columns = Math.max(1, Math.ceil(Math.sqrt(items.length)));
  const width = Math.max(280, ...items.map((item) => item.width));
  const height = Math.max(220, ...items.map((item) => item.height));
  const x = Math.min(origin?.x ?? 0, 100_000 - (columns - 1) * (width + 32));
  const y = Math.min(
    origin?.y ?? 0,
    100_000 - Math.max(0, Math.ceil(items.length / columns) - 1) * (height + 32),
  );
  return items.map((item, index) => ({
    ...item,
    x: x + (index % columns) * (width + 32),
    y: y + Math.floor(index / columns) * (height + 32),
  }));
}

export function arrangeCanvas(items: CanvasItem[], selected: string[]): CanvasItem[] {
  const chosen = new Set(
    selected.length ? selected : items.filter((item) => !item.group).map((item) => item.id),
  );
  const roots = items.filter((item) => {
    if (!chosen.has(item.id) || item.locked) return false;
    let parent = item.group;
    while (parent) {
      if (chosen.has(parent)) return false;
      parent = items.find((item) => item.id === parent)?.group;
    }
    return true;
  });
  const moved = new Map<string, CanvasItem>();
  for (const arranged of arrangeItems(roots)) {
    const root = roots.find((item) => item.id === arranged.id) as CanvasItem;
    const ids = canvasSelection(items, [root.id]);
    const members = items.filter((item) => ids.has(item.id) && !item.locked);
    const dx = Math.max(
      -100_000 - Math.min(...members.map((item) => item.x)),
      Math.min(100_000 - Math.max(...members.map((item) => item.x)), arranged.x - root.x),
    );
    const dy = Math.max(
      -100_000 - Math.min(...members.map((item) => item.y)),
      Math.min(100_000 - Math.max(...members.map((item) => item.y)), arranged.y - root.y),
    );
    for (const member of members)
      moved.set(member.id, { ...member, x: member.x + dx, y: member.y + dy });
  }
  return items.map((item) => moved.get(item.id) ?? item);
}
