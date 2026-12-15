import { FileText, Flag, GripVertical, SlidersHorizontal, Unplug } from "lucide-react";
import { FileThumbnail } from "@/components/files/file-thumbnail";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { useFileMediaInfo } from "@/hooks/use-file-media-info";
import { useMessages, valueLabel } from "@/i18n";
import { canvasOutputType } from "@/lib/canvas";
import {
  type CanvasGeneration,
  canvasInputLabel,
  chooseVersion,
  currentVersion,
  generationVersions,
  versionFile,
} from "@/lib/canvas-creative";
import type { CanvasStore } from "@/lib/canvas-store";
import { taskInputs, taskOf } from "@/lib/canvas-tasks";
import type { ManagedFile } from "@/lib/files";
import { mediaAspectRatio } from "@/lib/media-info";
import { cn, formatBytes } from "@/lib/utils";

import { CanvasSelect } from "./canvas-select";
import { CanvasVersionReview } from "./canvas-versions";

export function MediaDetails({ sessionId, file }: { sessionId: string; file: ManagedFile }) {
  const { data } = useFileMediaInfo(sessionId, file, /^(video|audio|image)\//.test(file.mime));
  return (
    <span className="block truncate text-caption tabular-nums text-muted-foreground">
      {[
        data?.duration_seconds && `${Number(data.duration_seconds.toFixed(2))}s`,
        data?.width && data.height && `${data.width}×${data.height}`,
        data && mediaAspectRatio(data),
        formatBytes(file.size_bytes),
      ]
        .filter(Boolean)
        .join(" · ")}
    </span>
  );
}

type Props = { store: CanvasStore; node: CanvasGeneration; readonly: boolean; media: boolean };
const inputType = "application/x-morph-canvas-input";
export function InspectorInputs({
  store,
  node,
  readonly,
  media,
  onLocate,
}: Props & { onLocate: (id: string) => void }) {
  const t = useMessages();

  const document = store.getSnapshot().document;
  const inputs = (document.edges ?? []).filter((e) => e.target === node.id);
  const task = taskOf(node);
  const sources = task ? taskInputs(document, node.id) : [];
  const creative = !task && node.settings?.operation !== "depth";
  const reorder = creative && !readonly && inputs.length > 1;
  function move(id: string, to: number) {
    const from = inputs.findIndex((e) => e.id === id);
    if (!reorder || from < 0 || to === from || to < 0 || to >= inputs.length) return;
    const sorted = inputs.slice();
    sorted.splice(to, 0, ...sorted.splice(from, 1));
    let index = 0;
    store.change({
      ...document,
      edges: document.edges?.map((e) => (e.target === node.id ? sorted[index++] : e)),
    });
  }
  return (
    <ul className="space-y-1.5">
      {inputs.map((edge, index) => {
        const input = document.items.find((i) => i.id === edge.source);
        if (!input) return null;
        const name = canvasInputLabel(input);
        const file =
          input.kind === "file"
            ? input.file
            : input.kind === "generation"
              ? versionFile(document, currentVersion(document, input))?.file
              : undefined;
        const second = sources[1]?.id === input.id;
        const role =
          task && task !== "agent" && sources.length === 2
            ? task === "merge_video"
              ? second
                ? t("common.second")
                : t("common.first")
              : second
                ? t("common.audio")
                : t("common.picture")
            : null;
        return (
          <li
            key={edge.id}
            className="rounded-lg border border-border bg-muted/30 p-1.5"
            onDragOver={(event) => {
              if (reorder && event.dataTransfer.types.includes(inputType)) {
                event.preventDefault();
                event.stopPropagation();
                event.dataTransfer.dropEffect = "move";
              }
            }}
            onDrop={(event) => {
              if (!event.dataTransfer.types.includes(inputType)) return;
              event.stopPropagation();
              event.preventDefault();
              move(event.dataTransfer.getData(inputType), index);
            }}
          >
            <div className="flex items-center gap-1">
              {reorder && (
                <button
                  type="button"
                  draggable
                  aria-label={t("common.reorder", { 0: name })}
                  title={t("canvas.dragOrUseArrowKeysToReorder")}
                  className="cursor-grab rounded py-2 text-muted-foreground hover:bg-accent active:cursor-grabbing"
                  onDragStart={(e) => {
                    e.stopPropagation();
                    e.dataTransfer.effectAllowed = "move";
                    e.dataTransfer.setData(inputType, edge.id);
                  }}
                  onKeyDown={(e) => {
                    if (e.key === "ArrowUp" || e.key === "ArrowDown") {
                      e.preventDefault();
                      e.stopPropagation();
                      move(edge.id, index + (e.key === "ArrowUp" ? -1 : 1));
                    }
                  }}
                >
                  <GripVertical className="size-3.5" />
                </button>
              )}
              <button
                type="button"
                aria-label={t("common.locate", { 0: name })}
                onClick={() => onLocate(input.id)}
                title={t("common.locate", { 0: name })}
                className="flex min-w-0 flex-1 items-center gap-2 rounded text-left hover:text-primary"
              >
                {file && media ? (
                  <FileThumbnail
                    previewVideo
                    sessionId={store.sessionId}
                    file={file}
                    className="size-11 [&>img]:object-cover"
                  />
                ) : (
                  <span className="flex size-11 shrink-0 items-center justify-center rounded bg-muted text-caption uppercase">
                    {canvasOutputType(input)}
                  </span>
                )}
                <span className="min-w-0">
                  <span className="block truncate font-medium">
                    {role && `${role} · `}
                    {name}
                  </span>
                  {file && media && <MediaDetails sessionId={store.sessionId} file={file} />}
                </span>
              </button>
              <Button
                size="icon-xs"
                variant="ghost"
                disabled={readonly}
                aria-label={t("canvas.disconnect", { 0: name })}
                onClick={() =>
                  store.change({
                    ...document,
                    edges: document.edges?.filter((e) => e.id !== edge.id),
                  })
                }
              >
                <Unplug />
              </Button>
            </div>
            {creative && (
              <details className="group mt-1">
                <summary
                  className="flex cursor-pointer list-none items-center gap-1.5 px-1 text-caption text-muted-foreground hover:text-primary [&::-webkit-details-marker]:hidden"
                  aria-label={t("canvas.referenceSettingsFor", { 0: name })}
                >
                  <SlidersHorizontal className="size-3" />
                  <span className="capitalize">{valueLabel(edge.role ?? "reference")}</span> ·{" "}
                  {Math.round((edge.strength ?? 1) * 100)}%
                </summary>
                <fieldset disabled={readonly} className="mt-2 min-w-0 space-y-2">
                  <label className="col-span-full flex min-w-0 items-center gap-2 text-muted-foreground">
                    {t("common.role")}
                    <CanvasSelect
                      aria-label={t("canvas.referenceRoleFor", { 0: name })}
                      value={edge.role ?? "reference"}
                      className="flex-1"
                      onValueChange={(value) =>
                        store.change({
                          ...document,
                          edges: document.edges?.map((current) =>
                            current.id === edge.id
                              ? { ...current, role: value as typeof edge.role }
                              : current,
                          ),
                        })
                      }
                      options={[
                        "reference",
                        "style",
                        "composition",
                        "subject",
                        "mask",
                        "first_frame",
                        "last_frame",
                      ].map((value) => ({ value, label: valueLabel(value) }))}
                    />
                  </label>
                  <label className="col-span-full flex min-w-0 items-center gap-2 text-muted-foreground">
                    {t("common.strength")}
                    <Input
                      density="compact"
                      aria-label={t("canvas.referenceStrengthFor", { 0: name })}
                      type="range"
                      min={0}
                      max={1}
                      step={0.05}
                      value={edge.strength ?? 1}
                      onChange={(event) =>
                        store.change({
                          ...document,
                          edges: document.edges?.map((current) =>
                            current.id === edge.id
                              ? { ...current, strength: Number(event.target.value) }
                              : current,
                          ),
                        })
                      }
                      className="min-w-0 flex-1"
                    />
                    <span className="w-9 shrink-0 text-right tabular-nums">
                      {Math.round((edge.strength ?? 1) * 100)}%
                    </span>
                  </label>
                  <p className="text-caption text-muted-foreground">
                    {t("canvas.creativeGuidanceForChatModelSupportVaries")}
                  </p>
                </fieldset>
              </details>
            )}
          </li>
        );
      })}
    </ul>
  );
}

export function InspectorResults({ store, node, readonly, media }: Props) {
  const t = useMessages();

  const doc = store.getSnapshot().document;
  const versions = generationVersions(doc, node);
  const current = currentVersion(doc, node);
  if (!versions.length) return null;
  return (
    <section aria-label={t("common.savedResults")} className="mt-3 border-t border-border pt-2">
      <div className="flex items-center justify-between">
        <h4 className="font-medium">
          {t("common.resultsLabel")} {versions.length}
        </h4>
        <CanvasVersionReview store={store} node={node} inspector busy={readonly} />
      </div>
      <div className="flex gap-2 overflow-x-auto p-1">
        {versions.map((v, i) => {
          const file = versionFile(doc, v)?.file;
          const active = v.id === current?.id;
          return (
            <button
              type="button"
              key={v.id}
              aria-label={t("canvas.useVersionInProperties", { 0: i + 1 })}
              title={v.text || file?.name || t("canvas.outputUnavailable")}
              aria-pressed={active}
              disabled={readonly || (!!v.file_id && !file)}
              className={cn(
                "relative flex size-14 shrink-0 items-center justify-center rounded bg-muted disabled:opacity-60",
                active && "ring-2 ring-primary ring-offset-1",
              )}
              onClick={() => store.change(chooseVersion(doc, node.id, v.id))}
            >
              {file && media ? (
                <FileThumbnail sessionId={store.sessionId} file={file} />
              ) : (
                <FileText className="size-4" />
              )}
              <span className="absolute bottom-0 left-0 flex gap-1 rounded bg-background/90 px-1 text-caption">
                v{i + 1}
                {v.id === node.final_version && (
                  <Flag aria-label={t("common.final")} className="size-3 text-primary" />
                )}
              </span>
            </button>
          );
        })}
      </div>
    </section>
  );
}
