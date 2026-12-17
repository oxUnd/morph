import * as Popover from "@radix-ui/react-popover";
import { ArrowDownUp, Check, Info, Loader2, TriangleAlert } from "lucide-react";
import { lazy, Suspense, useSyncExternalStore } from "react";
import { Button } from "@/components/ui/button";
import { CloseButton } from "@/components/ui/close-button";
import { Input } from "@/components/ui/input";
import { PopoverContent } from "@/components/ui/popover";
import { useSessionStreams } from "@/hooks/use-session-stream";
import { quantity, useMessages } from "@/i18n";
import { canvasOutputType } from "@/lib/canvas";
import { useCanvas } from "@/lib/canvas-context";
import { type CanvasGeneration, canvasReferenceLabel } from "@/lib/canvas-creative";
import type { CanvasStore } from "@/lib/canvas-store";
import {
  availableTasks,
  type Task,
  taskInputFile,
  taskInputs,
  tasks,
  videoTaskSource,
} from "@/lib/canvas-tasks";
import { fileKey } from "@/lib/files";
import { toolDisplayName } from "@/lib/tool-labels";

const VideoTiming = lazy(() => import("./canvas-video-timing"));

export function TaskActivity({
  sessionId,
  turn,
  embedded = false,
}: {
  sessionId: string;
  turn: string;
  embedded?: boolean;
}) {
  const t = useMessages();

  const stream = useSessionStreams().get(sessionId);
  const { state } = useSyncExternalStore(stream.subscribe, stream.getSnapshot);
  const calls = new Map<string, { name: string; status: string }>();
  for (const item of state.items) {
    if (item.turnId !== turn || item.kind !== "tool") continue;
    calls.set(item.toolCallId, {
      name: toolDisplayName(item.tool, item.args),
      status: item.status,
    });
  }
  return (
    <section
      className={
        embedded
          ? "shrink-0 px-3 py-1 text-xs"
          : "min-h-16 flex-1 overflow-y-auto px-3 py-1 text-xs"
      }
      aria-label={t("common.taskActivity")}
    >
      {state.pending.some((item) => item.turnId === turn) && (
        <p className="text-primary">{t("canvas.waitingForInputInChat")}</p>
      )}
      {!calls.size && <span className="text-muted-foreground">{t("canvas.workingInChat")}</span>}
      {[...calls.entries()].slice(-4).map(([id, call]) => (
        <div key={id} className="flex items-center gap-2 py-1">
          {call.status === "running" ? (
            <Loader2 className="size-3 motion-safe:animate-spin" />
          ) : call.status === "done" ? (
            <Check className="size-3 text-primary" />
          ) : (
            <TriangleAlert className="size-3 text-warning" />
          )}
          <span className="truncate">{call.name}</span>
        </div>
      ))}
    </section>
  );
}

export function TaskControls({
  task,
  node,
  store,
  disabled,
  hideInputs = false,
  compactHint = false,
  onTimingBlocked,
  onReference,
  onRemove,
}: {
  task: Task;
  node: CanvasGeneration;
  store: CanvasStore;
  disabled: boolean;
  hideInputs?: boolean;
  compactHint?: boolean;
  onTimingBlocked?: (blocked: boolean) => void;
  onReference: (id: string) => void;
  onRemove?: (id: string) => void;
}) {
  const t = useMessages();

  const { document: doc, role } = store.getSnapshot();
  const shared = useCanvas()?.shared;
  const inputs = taskInputs(doc, node.id);
  const timed = task === "trim_video" || task === "extract_frame";
  const compatible = availableTasks(inputs).includes(task);
  const video = role === "owner" && !shared ? videoTaskSource(doc, task, inputs) : undefined;
  const hint = compatible ? tasks[task].hint : t("canvas.connectCompatibleInputsInProperties");
  const pair = inputs.length === 2 && task !== "agent";
  const swap = pair && inputs.every((item) => canvasOutputType(item) === "video");
  function update(patch: { start_time?: number; duration?: number }) {
    if (disabled || !Object.values(patch).every(Number.isFinite)) return;
    store.edit(
      doc.items.map((item) =>
        item.id === node.id ? { ...node, settings: { ...node.settings, ...patch } } : item,
      ),
      `timing:${node.id}`,
    );
  }
  return (
    <div
      className={
        video ? "flex flex-1 min-w-0 flex-col gap-2 text-caption" : "space-y-2 text-caption"
      }
    >
      <div className={video ? "flex items-center gap-2" : "space-y-2"}>
        <div className="flex flex-wrap items-center gap-2 text-primary">
          <span className="rounded bg-primary/10 px-1.5 py-0.5 font-medium">
            {task === "agent" ? t("common.chatAgent") : t("canvas.localFFmpeg")}
          </span>
          {!video && (
            <span className="text-muted-foreground">
              {quantity("canvas.inputCount", inputs.length)}
            </span>
          )}
          {compactHint && (
            <Popover.Root>
              <Popover.Trigger asChild>
                <Button
                  type="button"
                  variant="ghost"
                  size="icon-xs"
                  className="text-muted-foreground"
                  aria-label={t("canvas.aboutAgentTasks")}
                >
                  <Info />
                </Button>
              </Popover.Trigger>
              <PopoverContent
                data-canvas-control
                aria-label={t("canvas.aboutAgentTasks")}
                className="w-64 p-3 text-xs leading-5"
              >
                {hint}
              </PopoverContent>
            </Popover.Root>
          )}
          {swap && (
            <Button
              size="xs"
              variant="ghost"
              className="ml-auto"
              disabled={disabled}
              onClick={() =>
                store.change({
                  ...doc,
                  edges: doc.edges?.map((edge) =>
                    edge.target !== node.id
                      ? edge
                      : { ...edge, role: edge.source === inputs[1].id ? "subject" : "reference" },
                  ),
                })
              }
            >
              <ArrowDownUp />
              {t("common.swap")}
            </Button>
          )}
        </div>
        {!hideInputs && inputs.length > 0 && (
          <div
            className={
              video
                ? "min-w-0 flex-1"
                : task === "agent"
                  ? "space-y-1"
                  : "max-h-24 space-y-1 overflow-y-auto"
            }
          >
            {inputs.map((item, index) => {
              const file = taskInputFile(doc, item);
              const label = item.title?.trim() || file?.name || canvasReferenceLabel(item);
              const role = pair
                ? task === "merge_video"
                  ? index
                    ? t("common.second")
                    : t("common.first")
                  : index
                    ? t("common.audio")
                    : t("common.picture")
                : t("common.inputWithValue", { 0: index + 1 });
              return (
                <div key={item.id} className="flex items-center gap-1">
                  <button
                    type="button"
                    onClick={() => onReference(item.id)}
                    className="flex min-w-0 flex-1 items-center gap-2 rounded-md bg-muted px-2 py-1.5 text-left hover:bg-accent"
                    aria-label={`${role} ${label}`}
                    title={label}
                  >
                    {!video && <span className="w-12 shrink-0 text-muted-foreground">{role}</span>}
                    <span className="truncate">{label}</span>
                  </button>
                  {onRemove && (
                    <CloseButton
                      size="icon-xs"
                      aria-label={t("canvas.removeReference", { 0: label })}
                      onClick={() => onRemove(item.id)}
                    />
                  )}
                </div>
              );
            })}
          </div>
        )}
      </div>
      {!compactHint && !video && <p className="leading-4 text-muted-foreground">{hint}</p>}
      {video ? (
        <Suspense fallback={<p>{t("common.loading")}</p>}>
          <VideoTiming
            key={JSON.stringify([
              node.id,
              task,
              fileKey(video),
              video.version ?? video.modified_at,
            ])}
            sessionId={store.sessionId}
            file={video}
            compact={hideInputs}
            disabled={disabled}
            start={node.settings?.start_time ?? 0}
            length={task === "trim_video" ? (node.settings?.duration ?? 5) : undefined}
            onChange={update}
            onBlocked={onTimingBlocked}
          />
        </Suspense>
      ) : (
        timed && (
          <div className="flex gap-2">
            <label>
              {t("common.startS")}
              <Input
                density="compact"
                disabled={disabled}
                type="number"
                min={0}
                max={86400}
                step="any"
                value={node.settings?.start_time ?? 0}
                onChange={(e) => update({ start_time: e.target.valueAsNumber })}
              />
            </label>
            {task === "trim_video" && (
              <label>
                {t("common.lengthS")}
                <Input
                  density="compact"
                  disabled={disabled}
                  type="number"
                  min={1}
                  max={360}
                  step="any"
                  value={node.settings?.duration ?? 5}
                  onChange={(e) => update({ duration: e.target.valueAsNumber })}
                />
              </label>
            )}
          </div>
        )
      )}
    </div>
  );
}
