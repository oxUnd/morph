import { z } from "zod";
import type { ManagedFile } from "./files";

export const CANVAS_LIMIT = 300;
export const CANVAS_CARD_HEADER_HEIGHT = 24;
export const CANVAS_CARD_TITLE_SIZE = 10;
export const CANVAS_FORMAT = "morph.canvas";

const coordinate = z.number().finite().min(-100_000).max(100_000);
const fileSchema = z.object({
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
  z.object({ ...geometry, kind: z.literal("frame"), title: z.string().max(200) }),
  z.object({
    ...geometry,
    kind: z.literal("generation"),
    modality: z.enum(["text", "image", "video", "audio"]),
    prompt: z.string().max(20_000),
    settings: z
      .object({
        size: z.string().max(80).optional(),
        duration: z.number().min(1).max(120).optional(),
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
    items: z.array(itemSchema).max(CANVAS_LIMIT),
    edges: z
      .array(
        z.object({
          id: z.string().max(200),
          source: z.string().max(200),
          target: z.string().max(200),
          type: z.enum(["text", "image", "video", "audio", "file"]).optional(),
        }),
      )
      .max(900)
      .optional(),
    settings: z
      .object({ snap: z.boolean().optional(), autoCollect: z.boolean().optional() })
      .optional(),
  })
  .refine(
    (document) => new TextEncoder().encode(JSON.stringify(document)).byteLength <= 3 * 1024 * 1024,
    "Canvas layouts are limited to 3 MiB. Shorten notes or remove some items.",
  )
  .superRefine((document, context) => {
    const items = new Map(document.items.map((item) => [item.id, item]));
    for (const item of document.items) {
      if (item.kind !== "generation") continue;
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
    for (const edge of document.edges ?? []) {
      const key = `${edge.source}:${edge.target}`;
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
  nodes: CanvasRecord[];
  role?: "owner" | "editor" | "viewer";
  owner_id?: string;
  members?: CanvasMember[];
  comments?: CanvasComment[];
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

export function fitCanvas(items: Rect[], size: { width: number; height: number }): Viewport {
  const rect = bounds(items);
  if (!rect) return { x: 48, y: 48, zoom: 1 };
  const zoom = Math.max(
    CANVAS_ZOOM_MIN,
    Math.min(1.5, (size.width - 96) / rect.width, (size.height - 96) / rect.height),
  );
  return {
    zoom,
    x: (size.width - rect.width * zoom) / 2 - rect.x * zoom,
    y: (size.height - rect.height * zoom) / 2 - rect.y * zoom,
  };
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
