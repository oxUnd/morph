interface LayoutItem {
  id: string;
  kind: string;
  x: number;
  y: number;
  width: number;
  height: number;
  group?: string;
  locked?: boolean;
  status?: string;
  pinned?: boolean;
  output_ids?: string[];
  versions?: { file_id?: string }[];
  provenance?: { parent_id?: string };
}
export interface LayoutOptions {
  node_ids?: string[];
  direction?: "right" | "down";
  image_sizes?: Record<string, { width: number; height: number }>;
}
export interface LayoutResult {
  positions: { id: string; x: number; y: number }[];
  moved_count: number;
  skipped_count: number;
}
export function layoutCanvasGraph(
  document: { items: LayoutItem[]; edges?: { id: string; source: string; target: string }[] },
  options: LayoutOptions,
  dagre: unknown,
): LayoutResult;
