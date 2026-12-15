import { useQueries, useQuery } from "@tanstack/react-query";
import { Link2, Scissors } from "lucide-react";
import { useEffect, useRef, useState } from "react";
import { api, errorMessage } from "@/lib/api";
import { bounds, type CanvasItem, canvasFile, canvasOutputType, intersects } from "@/lib/canvas";
import {
  type CanvasGeneration,
  canvasReferenceLabel,
  currentVersion,
  versionFile,
} from "@/lib/canvas-creative";
import {
  followSettings,
  remapSources,
  type Settings,
  type Source,
  type Trim,
} from "@/lib/canvas-follow";
import type { CanvasStore } from "@/lib/canvas-store";
import { fileKey } from "@/lib/files";
import { mediaInfoRequests } from "@/lib/media-info";
import { CanvasButton as Button } from "./canvas-button";
import { CanvasInput } from "./canvas-fields";
import { type ModelCatalog, selectedModel } from "./canvas-reference-limits";
import { CanvasSelect } from "./canvas-select";
export function useCanvasFollow(
  store: CanvasStore,
  modality: CanvasGeneration["modality"],
  settings: Settings | undefined,
  inputs: CanvasItem[],
  nodeId?: string,
  catalog?: ModelCatalog,
) {
  const state = store.getSnapshot();
  const doc = state.document;
  const active =
    state.serverRuns &&
    state.role === "owner" &&
    (modality === "video" || modality === "image") &&
    (!settings?.operation || settings.operation === "generate");
  const models = useQuery({
    queryKey: ["canvas-models", store.sessionId],
    queryFn: () => api.canvasModels(store.sessionId),
    enabled: active && !catalog,
    staleTime: 60000,
    retry: false,
  });
  const controls = active
    ? selectedModel(catalog ?? models.data?.model_catalog, modality, settings)?.controls
    : undefined;
  const sources: Source[] = controls
    ? inputs.flatMap((item) => {
        const edge = nodeId
          ? doc.edges?.find((e) => e.target === nodeId && e.source === item.id)
          : undefined;
        const kind = canvasOutputType(item);
        if (edge?.role === "mask" || !["image", "video", "audio"].includes(kind)) return [];
        const file =
          item.kind === "file"
            ? item.file
            : item.kind === "generation"
              ? versionFile(doc, currentVersion(doc, item))?.file
              : undefined;
        return [
          {
            id: item.id,
            label: item.title || file?.name || canvasReferenceLabel(item),
            kind,
            file,
            subject: edge?.role === "subject",
          },
        ];
      })
    : [];
  const files = new Map(
    sources.flatMap((s) =>
      s.file
        ? [[`${fileKey(s.file)}:${s.file.version ?? s.file.modified_at}`, s.file] as const]
        : [],
    ),
  );
  const keys = [...files.keys()];
  const queries = useQueries({
    queries: [...files.values()].map((file) => ({
      queryKey: ["file-media", store.sessionId, fileKey(file), file.version ?? file.modified_at],
      queryFn: ({ signal }: { signal: AbortSignal }) =>
        mediaInfoRequests.run(() => api.fileMediaInfo(store.sessionId, file, signal), signal),
      staleTime: Infinity,
      retry: false,
      refetchOnWindowFocus: false,
    })),
  });
  for (const source of sources) {
    const file = source.file;
    if (file)
      source.info =
        queries[keys.indexOf(`${fileKey(file)}:${file.version ?? file.modified_at}`)]?.data;
  }
  const pending = queries.some((q) => q.isPending);
  if (
    !controls ||
    (!sources.length &&
      !settings?.duration_source &&
      !settings?.ratio_source &&
      !controls.ratios?.length)
  )
    return;
  const result = followSettings(controls, modality === "video", settings ?? {}, sources);
  return { ...result, pending, error: pending ? undefined : result.error };
}
export type Follow = ReturnType<typeof useCanvasFollow>;
export function FollowFields({
  follow,
  disabled,
  change,
  replace,
  labeled = false,
  store,
  nodeId,
}: {
  labeled?: boolean;
  follow: Follow;
  disabled?: boolean;
  change: (s: Settings) => void;
  store: CanvasStore;
  nodeId?: string;
  replace?: (id: string, newId: string) => void;
}) {
  if (!follow || (!follow.fields.length && !follow.error)) return null;
  return (
    <div className="space-y-1.5 text-[11px]">
      <div className="flex flex-wrap items-center gap-2">
        {follow.fields.map((field) => (
          <div key={field.label} className={labeled ? "min-w-0 flex-1" : "contents"}>
            {labeled && (
              <span className="mb-1 block text-muted-foreground">
                {field.label.replace("Generation ", "").replace(/^./, (s) => s.toUpperCase())}
              </span>
            )}
            <CanvasSelect
              aria-label={field.label}
              title={field.options.find((o) => o.value === field.value)?.label}
              value={field.value}
              options={field.options}
              disabled={disabled}
              onValueChange={(value) => change(field.change(value))}
              className={
                labeled
                  ? "w-full"
                  : "[&>button]:h-7 [&>button]:gap-2 [&>button]:rounded-full [&>button]:bg-muted/40"
              }
              display={
                <span className="flex items-center gap-1">
                  {field.linked && <Link2 className="size-3 text-primary" />}
                  {field.linked && follow.pending ? "Reading…" : field.display}
                </span>
              }
            />
          </div>
        ))}
      </div>
      {follow.error && (
        <p className="text-destructive [overflow-wrap:anywhere]" role="alert">
          {follow.error}
        </p>
      )}
      {!disabled &&
        !follow.pending &&
        follow.alternatives.map((seconds) => (
          <Button
            type="button"
            variant="outline"
            size="sm"
            key={seconds}
            className="mr-1 h-6 text-[11px]"
            onClick={() => change(follow.fields[0].change(`set:${seconds}`))}
          >
            Use {seconds}s
          </Button>
        ))}
      {follow.trim && !follow.pending && !disabled && (
        <TrimReference
          store={store}
          nodeId={nodeId}
          key={`${follow.trim.source.id}:${follow.trim.length}`}
          trim={follow.trim}
          replace={replace}
        />
      )}
    </div>
  );
}

export function remapFollow(settings: Settings | undefined, oldId: string, newId: string) {
  return remapSources(settings, (id) => (id === oldId ? newId : undefined));
}

function TrimReference({
  trim,
  replace,
  store,
  nodeId,
}: {
  trim: Trim;
  replace?: (oldId: string, newId: string) => void;
  store: CanvasStore;
  nodeId?: string;
}) {
  const { source, length, minimum } = trim;
  const [start, setStart] = useState(0);
  const [duration, setDuration] = useState(Math.min(360, length));
  const [error, setError] = useState("");
  const [busy, setBusy] = useState(false);
  const controller = useRef<AbortController | null>(null);
  useEffect(() => () => controller.current?.abort(), []);
  const max = source.info?.duration_seconds ?? 0;
  async function apply() {
    if (!source.file || busy) return;
    const doc = store.getSnapshot().document;
    const abort = new AbortController();
    controller.current = abort;
    setBusy(true);
    setError("");
    try {
      const result = await api.processMedia(
        store.sessionId,
        { operation: "trim_video", start_time: start, duration },
        [source.file],
        AbortSignal.any([abort.signal, AbortSignal.timeout(125000)]),
      );
      const state = store.getSnapshot();
      if (abort.signal.aborted) return;
      if (doc !== state.document || state.role !== "owner")
        throw new Error("Canvas changed. Find the trimmed copy in Files.");
      const original = doc.items.find((i) => i.id === source.id);
      if (!original) throw new Error("Source removed. Find the copy in Files.");
      const id = crypto.randomUUID();
      const card: CanvasItem = {
        id,
        kind: "file",
        file: canvasFile(result),
        x: original.x,
        y: original.y + original.height + 48,
        width: 300,
        height: 240,
      };
      for (const other of [...doc.items].sort((a, b) => a.y - b.y)) {
        if (intersects(card, other)) card.y = other.y + other.height + 48;
      }
      if (card.y > 100000) {
        const area = bounds(doc.items);
        if (!area || area.x + area.width + 48 > 100000)
          throw new Error("No room for a new card. Find the copy in Files.");
        card.x = area.x + area.width + 48;
        card.y = original.y;
      }
      store.change({
        ...doc,
        items: [
          ...doc.items.map((item) =>
            item.id === nodeId && item.kind === "generation"
              ? { ...item, settings: remapFollow(item.settings, source.id, id) }
              : item,
          ),
          card,
        ],
        edges: doc.edges?.map((edge) =>
          edge.target === nodeId && edge.source === source.id ? { ...edge, source: id } : edge,
        ),
      });
      if (store.getSnapshot().error)
        throw new Error(store.getSnapshot().error ?? "Unable to save copy.");
      replace?.(source.id, id);
    } catch (e) {
      if (!abort.signal.aborted) setError(errorMessage(e));
    } finally {
      if (!abort.signal.aborted) setBusy(false);
    }
  }
  return (
    <details className="rounded-lg border px-2 py-1.5">
      <summary className="cursor-pointer text-primary [overflow-wrap:anywhere]">
        Trim a copy · {source.label}
      </summary>
      <div className="mt-2 flex flex-wrap items-end gap-2">
        <label>
          Start (s)
          <CanvasInput
            className="w-20"
            type="number"
            step="any"
            min={0}
            max={max - duration}
            value={start}
            onChange={(e) => setStart(Number(e.target.value))}
          />
        </label>
        <label>
          Length (s)
          <CanvasInput
            className="w-20"
            type="number"
            step="any"
            min={Math.max(1, minimum)}
            max={Math.min(length, 360)}
            value={duration}
            onChange={(e) => setDuration(Number(e.target.value))}
          />
        </label>
        <Button
          type="button"
          size="sm"
          disabled={
            busy ||
            start < 0 ||
            duration < Math.max(1, minimum) ||
            duration > Math.min(360, length) ||
            start + duration > max + 0.000001
          }
          onClick={() => void apply()}
        >
          <Scissors />
          {busy ? "Trimming…" : "Use trimmed copy"}
        </Button>
      </div>
      <p className="mt-1 text-muted-foreground">
        Only this reference changes. The original stays on the canvas.
      </p>
      {error && <p role="alert">{error}</p>}
    </details>
  );
}
