import { ChevronDown } from "lucide-react";
import { type ReactNode, useId, useState } from "react";
import { Button } from "@/components/ui/button";
import { displayName, locale, msg, quantity, useMessages, valueLabel } from "@/i18n";
import type { api } from "@/lib/api";
import { type CanvasDocument, type CanvasItem, canvasOutputType } from "@/lib/canvas";
import type { CanvasGeneration } from "@/lib/canvas-creative";
import { taskOf } from "@/lib/canvas-tasks";
import { cn } from "@/lib/utils";

export type ModelCatalog = Awaited<ReturnType<typeof api.canvasModels>>["model_catalog"];
type Controls = ModelCatalog["image"][number]["controls"];
const kinds = ["image", "video", "audio"] as const;

function excessReferences(rows: { used: number; max: number; kind: string }[], overTotal: number) {
  const removals: string[] = [];
  for (const { used, max, kind } of rows) {
    if (used <= max) continue;
    const count = used - max;
    removals.push(quantity("canvas.references", count, { kind: valueLabel(kind) }));
    overTotal -= count;
  }
  if (overTotal > 0) {
    removals.push(
      quantity(removals.length ? "canvas.moreReferences" : "canvas.referenceCount", overTotal),
    );
  }
  return removals.length
    ? msg("canvas.removeOrChangeModel", { 0: new Intl.ListFormat(locale()).format(removals) })
    : "";
}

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
  const error = excessReferences(rows, total - maximum);
  const clips = rows.flatMap(({ kind, used, max: limit }) => {
    if (kind === "image" || !limit) return [];
    const min = controls[`reference_${kind}_min_seconds`];
    const max = controls[`reference_${kind}_max_seconds`];
    const sum = controls[`reference_${kind}_total_seconds`];
    const edit = kind === "video" && controls.reference_video_edit_min_seconds;
    const parts = [
      min && max
        ? msg("canvas.each", { min, max })
        : min
          ? msg("canvas.min", { min })
          : max
            ? msg("canvas.max", { max })
            : "",
      sum && msg("canvas.total", { sum }),
      edit && msg("canvas.edits", { edit }),
    ].filter(Boolean);
    return parts.length ? [{ kind, used, hint: parts.join(", "), sum }] : [];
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
  if (node?.kind !== "generation" || node.settings?.operation === "depth" || taskOf(node)) return;
  const ids = new Set(
    doc.edges
      ?.filter((edge) => edge.target === node.id && edge.role !== "mask")
      .map((edge) => edge.source),
  );
  const model = selectedModel(catalog, node.modality, node.settings);
  return referenceUsage(
    model?.controls,
    doc.items.filter((item) => ids.has(item.id)),
  );
}

export function selectedModel(
  catalog: ModelCatalog | undefined,
  modality: CanvasGeneration["modality"],
  settings: CanvasGeneration["settings"],
) {
  return catalog?.[modality]?.find((choice) => choice.key === (settings?.model_key ?? ""));
}

export type ReferenceUsage = ReturnType<typeof referenceUsage>;

function clipHints(usage: NonNullable<ReferenceUsage>, expanded: boolean) {
  const clips = usage.clips.filter((clip) => expanded || clip.used > 0);
  if (clips.length === 2 && clips[0].hint === clips[1].hint) {
    return [
      msg("canvas.videoAndAudio", {
        0: clips[0].hint,
        1: clips[0].sum ? msg("canvas.perType") : "",
      }),
    ];
  }
  return clips.map(({ kind, hint }) => `${displayName(kind)} · ${hint}`);
}

export function ReferenceMeter({
  usage,
  action,
  compact = false,
}: {
  compact?: boolean;
  usage: ReferenceUsage;
  action?: ReactNode;
}) {
  const t = useMessages();

  const [expanded, setExpanded] = useState(false);
  const detailsId = useId();
  if (!usage) return action ?? null;
  const hints = clipHints(usage, expanded);
  const counts = usage.rows.filter(
    (row) => expanded || (row.used > 0 && (row.max !== usage.maximum || row.used > row.max)),
  );
  return (
    <div className="grid min-w-0 grid-cols-1 gap-1.5 text-caption tabular-nums">
      <div className="flex flex-wrap items-center justify-between gap-1.5">
        {action}
        <Button
          size="compact"
          type="button"
          variant="ghost"
          className={cn("text-muted-foreground", !action && "w-full justify-start")}
          aria-expanded={expanded}
          aria-controls={detailsId}
          onClick={() => setExpanded(!expanded)}
        >
          {t("common.mediaLimits")}{" "}
          <span
            aria-live="polite"
            aria-atomic="true"
            className={cn(
              "font-medium",
              !action && "ml-auto",
              usage.total > usage.maximum && "text-destructive",
            )}
          >
            {usage.total}/{usage.maximum}
          </span>
          <ChevronDown aria-hidden className={expanded ? "rotate-180" : undefined} />
        </Button>
      </div>
      <div
        id={detailsId}
        hidden={!expanded && (compact || (!hints.length && !counts.length))}
        className={cn(
          "space-y-1 text-muted-foreground",
          expanded && "rounded-md bg-muted/60 px-2.5 py-2",
        )}
      >
        {(expanded || counts.length > 0) && (
          <div className="flex flex-wrap gap-x-3 gap-y-1 font-medium text-foreground">
            {counts.map(({ kind, used, max }) => (
              <span key={kind} className={used > max ? "text-destructive" : undefined}>
                {displayName(kind)} {used}/{max}
              </span>
            ))}
            {!usage.rows.length && t("canvas.thisModelAcceptsNoMediaReferences")}
          </div>
        )}
        {hints.map((text) => (
          <p key={text}>{text}</p>
        ))}
      </div>
      {usage.error && (
        <p role="alert" className="font-medium text-destructive">
          {usage.error}
        </p>
      )}
    </div>
  );
}
