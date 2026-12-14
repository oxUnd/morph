import type { api } from "@/lib/api";
import { type CanvasDocument, type CanvasItem, canvasOutputType } from "@/lib/canvas";
import type { CanvasGeneration } from "@/lib/canvas-creative";

export type ModelCatalog = Awaited<ReturnType<typeof api.canvasModels>>["model_catalog"];
type Controls = ModelCatalog["image"][number]["controls"];
const kinds = ["image", "video", "audio"] as const;

export function referenceUsage(controls: Controls, inputs: CanvasItem[]) {
  if (controls?.max_total_references === undefined) return;
  const types = inputs.map(canvasOutputType);
  const rows = kinds.map((kind) => ({
    kind,
    used: types.filter((type) => type === kind).length,
    max: controls[`max_reference_${kind}s`] ?? 0,
  }));
  const total = rows.reduce((sum, row) => sum + row.used, 0);
  const maximum = controls.max_total_references;
  const overflow = rows.find((row) => row.used > row.max);
  const excess = Math.max(overflow ? overflow.used - overflow.max : 0, total - maximum);
  const subject = overflow && excess === overflow.used - overflow.max ? `${overflow.kind} ` : "";
  const error =
    excess > 0
      ? `Remove ${excess} ${subject}reference${excess === 1 ? "" : "s"} or change model.`
      : "";
  const clips = kinds.slice(1).flatMap((kind) => {
    if (kind === "image" || !controls[`max_reference_${kind}s`]) return [];
    const min = controls[`reference_${kind}_min_seconds`];
    const max = controls[`reference_${kind}_max_seconds`];
    const sum = controls[`reference_${kind}_total_seconds`];
    const edit = kind === "video" && controls.reference_video_edit_min_seconds;
    const parts = [
      min && max ? `${min}–${max}s each` : min ? `min ${min}s` : max ? `max ${max}s` : "",
      sum && `${sum}s total`,
      edit && `edits ≥ ${edit}s`,
    ].filter(Boolean);
    return parts.length ? [`${kind === "audio" ? "Audio" : "Video"} · ${parts.join(", ")}`] : [];
  });
  return {
    rows: rows.filter((row) => row.max || row.used),
    total,
    maximum,
    error,
    clips,
    blocked(item: CanvasItem) {
      const row = rows.find((row) => row.kind === canvasOutputType(item));
      return !!row && (row.used >= row.max || total >= maximum);
    },
  };
}

export function stepUsage(
  catalog: ModelCatalog | undefined,
  doc: CanvasDocument,
  node?: CanvasItem,
) {
  if (node?.kind !== "generation" || node.settings?.operation === "depth") return;
  const ids = new Set(
    doc.edges
      ?.filter((edge) => edge.target === node.id && edge.role !== "mask")
      .map((edge) => edge.source),
  );
  return selectedUsage(
    catalog,
    node.modality,
    node.settings,
    doc.items.filter((item) => ids.has(item.id)),
  );
}

export function selectedUsage(
  catalog: ModelCatalog | undefined,
  modality: CanvasGeneration["modality"],
  settings: CanvasGeneration["settings"],
  items: CanvasItem[],
) {
  const model = catalog?.[modality]?.find((choice) => choice.key === (settings?.model_key ?? ""));
  return referenceUsage(model?.controls, items);
}

export function ReferenceMeter({ usage }: { usage: ReturnType<typeof referenceUsage> }) {
  if (!usage) return null;
  return (
    <div
      className="space-y-1.5 rounded-lg border border-border bg-muted/30 px-3 py-2 text-[11px] tabular-nums"
      aria-live="polite"
    >
      <div className="flex items-center justify-between font-medium">
        <span>References</span>
        <span className={usage.error ? "text-destructive" : "text-primary"}>
          {usage.total} / {usage.maximum}
        </span>
      </div>
      <div className="flex flex-wrap gap-x-3 gap-y-1">
        {usage.rows.map(({ kind, used, max }) => (
          <span key={kind} className={used > max ? "text-destructive" : "text-muted-foreground"}>
            {kind[0].toUpperCase() + kind.slice(1)} {used}/{max}
          </span>
        ))}
      </div>
      {usage.clips.map((text) => (
        <p key={text} className="text-muted-foreground">
          {text}
        </p>
      ))}
      {usage.error && (
        <p role="alert" className="font-medium text-destructive">
          {usage.error}
        </p>
      )}
    </div>
  );
}
