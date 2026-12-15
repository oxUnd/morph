import {
  ChevronDown,
  FileText,
  Image as ImageIcon,
  Layers,
  Music2,
  Play,
  Plus,
  Square,
  Type,
  Unplug,
  Video,
  X,
} from "lucide-react";
import { useSyncExternalStore } from "react";
import { useSessionStreams } from "@/hooks/use-session-stream";
import { CANVAS_LIMIT, type CanvasItem, canvasObjectCount, canvasOutputType } from "@/lib/canvas";
import { useCanvas } from "@/lib/canvas-context";
import { canvasInputLabel, canvasReferenceLabel } from "@/lib/canvas-creative";
import { canvasRunScope, canvasRunSelection } from "@/lib/canvas-selection";
import type { CanvasStore } from "@/lib/canvas-store";
import { taskOf, tasks } from "@/lib/canvas-tasks";
import { CanvasButton as Button } from "./canvas-button";
import { DepthSettings } from "./canvas-depth";
import { CanvasInput, CanvasSummary } from "./canvas-fields";
import { FollowFields, useCanvasFollow } from "./canvas-follow";
import { CanvasMenu, CanvasMenuAction } from "./canvas-menu";
import { type ModelCatalog, ReferenceMeter, stepUsage } from "./canvas-reference-limits";
import { CanvasSelect } from "./canvas-select";
import { CanvasCreativeSettings } from "./canvas-settings";

function useWorkflow(store: CanvasStore) {
  const runner = useSessionStreams().get(store.sessionId).canvasWorkflow;
  const progress = useSyncExternalStore(runner.subscribe, runner.getSnapshot);
  return { runner, progress };
}

export function CanvasRunControls({ store, selected }: { store: CanvasStore; selected: string[] }) {
  const { runner, progress } = useWorkflow(store);
  const shared = useCanvas()?.shared;
  const state = store.getSnapshot();
  const nodes = state.document.items.filter((item) => item.kind === "generation");
  if (!nodes.length) return null;
  const targets = canvasRunSelection(state.document, selected);
  const batch = nodes.filter((node) => !taskOf(node)).map((node) => node.id);
  const effective = selected.length ? targets : batch;
  const hasTask = nodes.some((node) => targets.includes(node.id) && taskOf(node));
  const mixed = hasTask && targets.length > 1;
  const single = hasTask && !mixed;
  const scope = canvasRunScope(state.document, effective);
  const disabled = state.role !== "owner" || !state.ready || shared;
  const selectionUnavailable = !effective.length || mixed;
  if (progress.running)
    return (
      <Button
        size="sm"
        variant="outline"
        onClick={() => void runner.cancel()}
        aria-label="Stop workflow"
      >
        <Square className="size-3" />
        <span>
          {progress.completed}/{progress.total}
        </span>
        <span className="hidden @min-[480px]/canvas:inline">Stop</span>
      </Button>
    );
  return (
    <div className="flex shrink-0 items-center rounded-md bg-primary text-primary-foreground">
      <Button
        size="sm"
        className="rounded-r-none shadow-none"
        disabled={disabled || selectionUnavailable}
        aria-label={
          selected.length
            ? "Run selected"
            : nodes.length !== batch.length
              ? "Run generation steps"
              : "Run all"
        }
        title={
          mixed
            ? "Run one task at a time."
            : selectionUnavailable
              ? "Select a generation step or a frame containing steps to run."
              : selected.length
                ? `Run ${targets.length} selected steps${scope.dependencies.length ? ` with ${scope.dependencies.length} connected dependencies` : ""}`
                : `Run all ${batch.length} generation steps`
        }
        onClick={() => {
          if (effective.length) void runner.run(effective);
        }}
      >
        <Play />
        <span className="hidden @min-[480px]/canvas:inline">Run</span>
      </Button>
      <CanvasMenu
        label="Run workflow"
        align="end"
        trigger={
          <Button
            size="icon-sm"
            className="rounded-l-none border-l border-white/20 shadow-none"
            disabled={disabled}
            aria-label="Workflow run options"
          >
            <ChevronDown />
          </Button>
        }
      >
        <section aria-label="Workflow execution scope" className="px-2 py-2 text-[11px]">
          {nodes.length !== batch.length && (
            <p className="mb-1 text-muted-foreground">
              Run tasks individually. Batch runs only include generation steps.
            </p>
          )}
          {selectionUnavailable ? (
            <p className="text-muted-foreground">
              {mixed
                ? "Select one task or only generation steps."
                : "This selection has no generation steps."}
            </p>
          ) : (
            <>
              <p className="font-medium">
                {selected.length ? "Selected targets" : "All targets"} · {scope.targets.length}
              </p>
              <ul className="mt-1 max-h-24 space-y-0.5 overflow-auto text-muted-foreground">
                {scope.targets.map((item) => (
                  <li key={item.id} className="truncate" title={item.id}>
                    {canvasReferenceLabel(item)}
                  </li>
                ))}
              </ul>
              {scope.dependencies.length > 0 && (
                <>
                  <p className="mt-2 font-medium">
                    Connected dependencies · {scope.dependencies.length}
                  </p>
                  <ul className="mt-1 max-h-24 space-y-0.5 overflow-auto text-muted-foreground">
                    {scope.dependencies.map((item) => (
                      <li key={item.id} className="truncate" title={item.id}>
                        {canvasReferenceLabel(item)}
                      </li>
                    ))}
                  </ul>
                  <p className="mt-1 text-muted-foreground">
                    Chat reuses matching completed inputs and runs dependencies that need updates.
                  </p>
                </>
              )}
            </>
          )}
        </section>
        <CanvasMenuAction
          icon={Play}
          disabled={!targets.length || mixed}
          onClick={() => void runner.run(targets)}
          description={single ? "Use current results only" : "Include connected dependencies"}
        >
          Run selected steps
        </CanvasMenuAction>
        <CanvasMenuAction
          icon={Play}
          disabled={!batch.length}
          onClick={() => void runner.run(batch)}
          description={`Rerun all ${batch.length} generation steps`}
        >
          {batch.length === nodes.length ? "Run entire workflow" : "Run generation steps"}
        </CanvasMenuAction>
      </CanvasMenu>
    </div>
  );
}

export function CanvasWorkflowNotice({ store }: { store: CanvasStore }) {
  const { runner, progress } = useWorkflow(store);
  const shared = useCanvas()?.shared;
  const canRetry =
    store.getSnapshot().role === "owner" &&
    !shared &&
    !progress.running &&
    !!progress.error &&
    progress.steps.some((step) => !["completed", "reused"].includes(step.status));
  if (!progress.error && !progress.running) return null;
  const task = taskOf(
    store.getSnapshot().document.items.find((item) => item.id === progress.current),
  );
  return (
    <p
      role={progress.error ? "alert" : "status"}
      className={`px-3 py-2 text-xs ${progress.error ? "text-destructive" : "text-muted-foreground"}`}
    >
      {progress.error ??
        (task
          ? task === "agent"
            ? "Working in Chat. Check the conversation for approvals."
            : "Processing locally with FFmpeg. No model call."
          : store.getSnapshot().serverRuns
            ? `Chat is running this workflow · ${progress.completed} of ${progress.total} completed · ${progress.active.length} active steps. Follow progress and approvals in the conversation; results stay in their steps.`
            : `Running ${Math.min(progress.total, progress.completed + 1)} of ${progress.total} · approvals and live output appear in chat.`)}
      {canRetry && (
        <Button
          size="sm"
          variant="outline"
          className="ml-2"
          onClick={() => void runner.retryIncomplete()}
        >
          Retry incomplete steps
        </Button>
      )}
    </p>
  );
}

function itemIcon(item: CanvasItem) {
  const type = canvasOutputType(item);
  return type === "image"
    ? ImageIcon
    : type === "video"
      ? Video
      : type === "audio"
        ? Music2
        : type === "text"
          ? Type
          : FileText;
}

export function CanvasWorkflowPanel({
  catalog,
  store,
  selected,
  onClose,
  onSelect,
}: {
  store: CanvasStore;
  selected: string[];
  onClose: () => void;
  onSelect: (ids: string[]) => void;
  catalog?: ModelCatalog;
}) {
  const { progress } = useWorkflow(store);
  const state = store.getSnapshot();
  const document = state.document;
  const items = document.items;
  const node = selected.length === 1 ? items.find((item) => item.id === selected[0]) : undefined;
  const follow = useCanvasFollow(
    store,
    node?.kind === "generation" ? node.modality : "text",
    node?.kind === "generation" ? node.settings : undefined,
    (document.edges ?? [])
      .filter((e) => e.target === node?.id)
      .flatMap((e) => items.find((i) => i.id === e.source) ?? []),
    node?.id,
    catalog,
  );
  if (!node || node.kind === "note") return null;
  const step = progress.steps.find((step) => step.node_id === node.id);
  const participating =
    progress.running &&
    (progress.steps.length
      ? !!step && !["completed", "reused", "cancelled", "failed", "blocked"].includes(step.status)
      : true);
  const readonly = state.role === "viewer" || participating || node.locked;
  function patch(patch: Partial<CanvasItem>) {
    store.change(
      {
        ...document,
        items: items.map((item) =>
          item.id === node?.id ? ({ ...item, ...patch } as CanvasItem) : item,
        ),
        edges: document.edges?.map((edge) =>
          edge.source === node?.id && "modality" in patch && patch.modality
            ? { ...edge, type: patch.modality }
            : edge,
        ),
      },
      `configure:${node?.id}`,
    );
  }
  const Icon = node.kind === "frame" ? Layers : itemIcon(node);
  const inputs = (document.edges ?? []).filter((edge) => edge.target === node.id);
  const usage = stepUsage(catalog, document, node);
  const task = taskOf(node);
  const downstream = new Set([node.id]);
  for (let pass = 0; pass < items.length; pass++) {
    const count = downstream.size;
    for (const edge of document.edges ?? [])
      if (downstream.has(edge.source)) downstream.add(edge.target);
    if (downstream.size === count) break;
  }
  const candidates = items.filter(
    (item) =>
      item.kind !== "frame" &&
      !downstream.has(item.id) &&
      !inputs.some((edge) => edge.source === item.id),
  );
  return (
    <aside
      aria-label="Canvas properties"
      data-canvas-control
      className="absolute inset-x-3 bottom-16 z-30 flex max-h-[55%] flex-col overflow-hidden rounded border border-border bg-card shadow-lg @min-[760px]/canvas:static @min-[760px]/canvas:max-h-full @min-[760px]/canvas:w-72 @min-[760px]/canvas:shrink-0 @min-[760px]/canvas:rounded-none @min-[760px]/canvas:border-y-0 @min-[760px]/canvas:border-r-0 @min-[760px]/canvas:shadow-none"
    >
      <header className="flex h-7 shrink-0 items-center gap-1.5 border-b border-border px-3">
        <Icon className="size-4 text-primary" />
        <h3 className="min-w-0 flex-1 truncate text-xs font-medium">
          {node.kind === "generation"
            ? task
              ? tasks[task].title
              : `${node.modality[0].toUpperCase()}${node.modality.slice(1)} generation`
            : node.kind === "frame"
              ? "Frame"
              : "Reference"}
        </h3>
        <Button size="icon-sm" variant="ghost" aria-label="Close properties" onClick={onClose}>
          <X />
        </Button>
      </header>
      <div className="min-h-0 overflow-y-auto overscroll-contain p-2 text-[11px]">
        {node.locked && (
          <p className="mb-3 rounded-md bg-muted p-2 text-muted-foreground">
            Locked. Unlock this item to edit its properties.
          </p>
        )}
        {node.kind === "generation" && (
          <>
            <fieldset disabled={readonly} className="min-w-0 space-y-3">
              <section aria-label="Generation inputs" className="space-y-2">
                <div className="flex items-center gap-2">
                  <h4 className="flex-1 font-medium">
                    Inputs <span className="ml-1 text-muted-foreground">{inputs.length}</span>
                  </h4>
                  <CanvasMenu
                    label="Choose workflow input"
                    align="end"
                    trigger={
                      <Button
                        size="sm"
                        variant="ghost"
                        disabled={readonly || !candidates.length}
                        aria-label="Add workflow input"
                      >
                        <Plus />
                        Add
                      </Button>
                    }
                  >
                    {candidates.map((item) => (
                      <CanvasMenuAction
                        key={item.id}
                        disabled={usage?.blocked(item)}
                        icon={itemIcon(item)}
                        onClick={() =>
                          store.change({
                            ...document,
                            edges: [
                              ...(document.edges ?? []),
                              {
                                id: crypto.randomUUID(),
                                source: item.id,
                                target: node.id,
                                type: canvasOutputType(item),
                              },
                            ],
                          })
                        }
                        description={canvasOutputType(item)}
                      >
                        {canvasInputLabel(item)}
                      </CanvasMenuAction>
                    ))}
                  </CanvasMenu>
                </div>
                <ReferenceMeter usage={usage} />
                {!inputs.length && (
                  <p className="rounded-lg border border-dashed border-border p-3 leading-5 text-muted-foreground">
                    Connect a note, reference or previous step to guide this result.
                  </p>
                )}
                <ul className="space-y-1">
                  {inputs.map((edge) => {
                    const input = items.find((item) => item.id === edge.source);
                    if (!input) return null;
                    const InputIcon = itemIcon(input);
                    const name = canvasInputLabel(input);
                    return (
                      <li
                        key={edge.id}
                        className="grid grid-cols-[auto_minmax(0,1fr)_auto] items-center gap-2 rounded-md bg-muted px-2 py-1"
                      >
                        <InputIcon className="size-3.5 shrink-0 text-muted-foreground" />
                        <span className="truncate" title={name}>
                          {name}
                        </span>
                        <Button
                          size="icon-sm"
                          variant="ghost"
                          aria-label={`Disconnect ${name}`}
                          onClick={() =>
                            store.change({
                              ...document,
                              edges: document.edges?.filter((current) => current.id !== edge.id),
                            })
                          }
                        >
                          <Unplug />
                        </Button>
                        {!task && (
                          <>
                            <label className="col-span-full flex min-w-0 items-center gap-2 text-muted-foreground">
                              Role
                              <CanvasSelect
                                aria-label={`Reference role for ${name}`}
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
                                ].map((value) => ({ value, label: value.replaceAll("_", " ") }))}
                              />
                            </label>
                            <label className="col-span-full flex min-w-0 items-center gap-2 text-muted-foreground">
                              Strength
                              <CanvasInput
                                aria-label={`Reference strength for ${name}`}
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
                          </>
                        )}
                      </li>
                    );
                  })}
                </ul>
              </section>
              {!task && (
                <details className="border-t border-border pt-3">
                  <CanvasSummary>Settings</CanvasSummary>
                  <div className="mt-3 space-y-3">
                    {node.settings?.operation === "depth" ? (
                      <DepthSettings
                        settings={node.settings}
                        change={(settings) => patch({ settings })}
                      />
                    ) : (
                      <>
                        <FollowFields
                          store={store}
                          nodeId={node.id}
                          follow={follow}
                          disabled={readonly}
                          change={(settings) => patch({ settings })}
                        />
                        <CanvasCreativeSettings
                          follow={follow}
                          sessionId={store.sessionId}
                          modality={node.modality}
                          settings={node.settings}
                          onChange={(settings) => patch({ settings })}
                          disabled={readonly}
                          server={state.serverRuns && state.role === "owner"}
                        />
                        <label className="block text-muted-foreground">
                          Output
                          <CanvasSelect
                            aria-label="Generation output type"
                            value={node.modality}
                            className="mt-1 w-full"
                            onValueChange={(value) =>
                              patch({
                                modality: value as "text" | "image" | "video" | "audio",
                                settings: {
                                  ...node.settings,
                                  model: undefined,
                                  model_key: undefined,
                                  size: undefined,
                                  duration: undefined,
                                  duration_source: undefined,
                                  ratio: undefined,
                                  ratio_source: undefined,
                                },
                              })
                            }
                            options={["text", "image", "video", "audio"].map((value) => ({
                              value,
                              label: value,
                            }))}
                          />
                        </label>
                      </>
                    )}
                  </div>
                </details>
              )}
            </fieldset>
            <p className="mt-4 text-[11px] leading-5 text-muted-foreground">
              {task ? (
                tasks[task].hint
              ) : node.settings?.operation === "depth" ? (
                "Uses the local vid_depth extension and one connected video."
              ) : (
                <>
                  Uses your configured {node.modality} model. Connected steps run first. Model usage
                  and normal approvals apply.
                </>
              )}
            </p>
            {node.status === "running" && !progress.running && (
              <p role="status" className="mt-3 text-muted-foreground">
                {state.serverRuns
                  ? "Refresh the server workflow status before retrying this saved step. Completed files remain available."
                  : "This saved step was running in another page. Check chat before retrying; reloading does not resume the remaining workflow."}
              </p>
            )}
          </>
        )}
        {node.kind === "frame" && (
          <label className="block font-medium">
            Frame name
            <CanvasInput
              aria-label="Frame name"
              maxLength={200}
              disabled={readonly}
              value={node.title}
              onChange={(event) => patch({ title: event.target.value })}
              className="mt-2 font-normal"
            />
          </label>
        )}
        {node.kind === "file" && (
          <>
            <p className="break-words font-medium">{node.file.name}</p>
            <p className="mt-1 text-[11px] uppercase text-muted-foreground">{node.file.mime}</p>
            <Button
              size="sm"
              variant="secondary"
              className="mt-4 w-full"
              disabled={readonly || canvasObjectCount(items) >= CANVAS_LIMIT}
              onClick={() => {
                const type = canvasOutputType(node);
                const id = crypto.randomUUID();
                store.change({
                  ...document,
                  items: [
                    ...items,
                    {
                      id,
                      kind: "generation",
                      modality: type === "file" ? "text" : type,
                      prompt:
                        node.provenance?.prompt ??
                        node.file.generation?.prompt ??
                        "Create a variation of the connected reference.",
                      x: Math.min(100_000, node.x + node.width + 48),
                      y: node.y,
                      width: 280,
                      height: 240,
                      status: "idle",
                      provenance: { parent_id: node.id },
                    },
                  ],
                  edges: [
                    ...(document.edges ?? []),
                    { id: crypto.randomUUID(), source: node.id, target: id, type },
                  ],
                });
                onSelect([id]);
              }}
            >
              Create variant step
            </Button>
            {(node.provenance || node.file.generation) && (
              <details className="mt-5 border-t border-border pt-3">
                <CanvasSummary>Source & prompt</CanvasSummary>
                <p className="mt-3 whitespace-pre-wrap break-words leading-5 text-muted-foreground">
                  {node.provenance?.prompt ?? node.file.generation?.prompt ?? "Prompt unavailable"}
                </p>
                <p className="mt-2 break-all text-[10px] text-muted-foreground">
                  {node.provenance?.parent_id
                    ? `Parent: ${node.provenance.parent_id}`
                    : (node.file.generation?.tool ?? "Generated result")}
                </p>
              </details>
            )}
          </>
        )}
      </div>
    </aside>
  );
}
