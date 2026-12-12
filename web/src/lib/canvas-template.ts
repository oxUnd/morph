import { bounds, type CanvasDocument, canvasSchema } from "./canvas";

export function appendCanvas(
  current: CanvasDocument,
  source: CanvasDocument,
  template = false,
): CanvasDocument {
  const ids = new Map<string, string>(source.items.map((item) => [item.id, crypto.randomUUID()]));
  const rect = bounds(current.items);
  const origin = bounds(source.items);
  const dx = rect ? rect.x + rect.width + 48 - (origin?.x ?? 0) : 0;
  const items = source.items.map((item) => ({
    ...item,
    id: ids.get(item.id) as string,
    x: Math.max(-100_000, Math.min(100_000, item.x + dx)),
    group: item.group ? ids.get(item.group) : undefined,
    provenance: item.provenance
      ? { ...item.provenance, parent_id: ids.get(item.provenance.parent_id ?? "") }
      : undefined,
    ...(item.kind === "generation"
      ? {
          status: template || item.status === "running" ? ("stale" as const) : item.status,
          run_turn_id: undefined,
          fingerprint: undefined,
          output_ids: item.output_ids?.map((id) => ids.get(id)).filter((id): id is string => !!id),
          versions: template
            ? undefined
            : item.versions?.map((version) => ({
                ...version,
                file_id: version.file_id
                  ? (ids.get(version.file_id) ?? crypto.randomUUID())
                  : undefined,
              })),
          active_version: template ? undefined : item.active_version,
          final_version: template ? undefined : item.final_version,
          output_text: template ? undefined : item.output_text,
        }
      : {}),
  }));
  return canvasSchema.parse({
    ...current,
    items: [...current.items, ...items],
    edges: [
      ...(current.edges ?? []),
      ...(source.edges ?? []).map((edge) => ({
        ...edge,
        id: crypto.randomUUID(),
        source: ids.get(edge.source),
        target: ids.get(edge.target),
      })),
    ],
  });
}
