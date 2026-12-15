import {
  ArrowUpRight,
  ChevronDown,
  FileText,
  Image as ImageIcon,
  Layers,
  Music2,
  Play,
  Plus,
  Square,
  Type,
  Video,
} from "lucide-react";
import { useRef, useSyncExternalStore } from "react";
import { Button } from "@/components/ui/button";
import { CloseButton } from "@/components/ui/close-button";
import { Input } from "@/components/ui/input";
import { useSessionStreams } from "@/hooks/use-session-stream";
import { displayName, useMessages, valueLabel } from "@/i18n";
import { CANVAS_LIMIT, type CanvasItem, canvasObjectCount, canvasOutputType } from "@/lib/canvas";
import { useCanvas } from "@/lib/canvas-context";
import {
  canvasInputLabel,
  canvasReferenceLabel,
  currentVersion,
  versionFile,
} from "@/lib/canvas-creative";
import { canvasRunScope, canvasRunSelection } from "@/lib/canvas-selection";
import type { CanvasStore } from "@/lib/canvas-store";
import { availableTasks, taskInputs, taskOf, tasks } from "@/lib/canvas-tasks";
import { DepthSettings } from "./canvas-depth";
import { CanvasSummary } from "./canvas-fields";
import { CanvasFile } from "./canvas-file";
import { FollowFields, useCanvasFollow } from "./canvas-follow";
import { InspectorInputs, InspectorResults, MediaDetails } from "./canvas-inspector";
import { CanvasMenu, CanvasMenuAction } from "./canvas-menu";
import { GenerationElapsed, promptHints } from "./canvas-prompt";
import {
  type ModelCatalog,
  ReferenceMeter,
  selectedModel,
  stepUsage,
} from "./canvas-reference-limits";
import { CanvasSelect } from "./canvas-select";
import { CanvasCreativeSettings, resultSettings } from "./canvas-settings";
import { TaskActivity, TaskControls } from "./canvas-task-controls";
import { CanvasTextarea } from "./canvas-textarea";

function useWorkflow(store: CanvasStore) {
  const runner = useSessionStreams().get(store.sessionId).canvasWorkflow;
  const progress = useSyncExternalStore(runner.subscribe, runner.getSnapshot);
  return { runner, progress };
}

export function CanvasRunControls({ store, selected }: { store: CanvasStore; selected: string[] }) {
  const t = useMessages();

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
        size="toolbar"
        variant="outline"
        onClick={() => void runner.cancel()}
        aria-label={t("common.stopWorkflow")}
      >
        <Square className="size-3" />
        <span>
          {progress.completed}/{progress.total}
        </span>
        <span className="hidden @min-[480px]/canvas:inline">{t("common.stop")}</span>
      </Button>
    );
  return (
    <div className="flex shrink-0 items-center rounded-md bg-primary text-primary-foreground">
      <Button
        size="toolbar"
        className="rounded-r-none shadow-none"
        disabled={disabled || selectionUnavailable}
        aria-label={
          selected.length
            ? t("common.runSelected")
            : nodes.length !== batch.length
              ? t("canvas.runGenerationSteps")
              : t("common.runAll")
        }
        title={
          mixed
            ? t("canvas.runOneTaskAtATime")
            : selectionUnavailable
              ? t("canvas.selectAGenerationStepOrAFrameContaining")
              : selected.length
                ? t("canvas.runSelectedSteps", {
                    0: targets.length,
                    1: scope.dependencies.length
                      ? t("canvas.withDependencies", { count: scope.dependencies.length })
                      : "",
                  })
                : t("canvas.runAllGenerationSteps", { 0: batch.length })
        }
        onClick={() => {
          if (effective.length) void runner.run(effective);
        }}
      >
        <Play />
        <span className="hidden @min-[480px]/canvas:inline">{t("common.run")}</span>
      </Button>
      <CanvasMenu
        label={t("common.runWorkflow")}
        align="end"
        trigger={
          <Button
            size="toolbar-icon"
            className="rounded-l-none border-l border-primary-foreground/20 shadow-none"
            disabled={disabled}
            aria-label={t("canvas.workflowRunOptions")}
          >
            <ChevronDown />
          </Button>
        }
      >
        <section aria-label={t("canvas.workflowExecutionScope")} className="px-2 py-2 text-caption">
          {nodes.length !== batch.length && (
            <p className="mb-1 text-muted-foreground">
              {t("canvas.runTasksIndividuallyBatchRunsOnlyIncludeGeneration")}
            </p>
          )}
          {selectionUnavailable ? (
            <p className="text-muted-foreground">
              {mixed
                ? t("canvas.selectOneTaskOrOnlyGenerationSteps")
                : t("canvas.thisSelectionHasNoGenerationSteps")}
            </p>
          ) : (
            <>
              <p className="font-medium">
                {selected.length ? t("canvas.selectedTargets") : t("common.allTargets")} ·{" "}
                {scope.targets.length}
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
                    {t("canvas.connectedDependencies")} {scope.dependencies.length}
                  </p>
                  <ul className="mt-1 max-h-24 space-y-0.5 overflow-auto text-muted-foreground">
                    {scope.dependencies.map((item) => (
                      <li key={item.id} className="truncate" title={item.id}>
                        {canvasReferenceLabel(item)}
                      </li>
                    ))}
                  </ul>
                  <p className="mt-1 text-muted-foreground">
                    {t("canvas.chatReusesMatchingCompletedInputsAndRunsDependencies")}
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
          description={
            single ? t("canvas.useCurrentResultsOnly") : t("canvas.includeConnectedDependencies")
          }
        >
          {t("canvas.runSelectedStepsLabel")}
        </CanvasMenuAction>
        <CanvasMenuAction
          icon={Play}
          disabled={!batch.length}
          onClick={() => void runner.run(batch)}
          description={t("canvas.rerunAllGenerationSteps", { 0: batch.length })}
        >
          {batch.length === nodes.length
            ? t("canvas.runEntireWorkflow")
            : t("canvas.runGenerationSteps")}
        </CanvasMenuAction>
      </CanvasMenu>
    </div>
  );
}

export function CanvasWorkflowNotice({ store }: { store: CanvasStore }) {
  const t = useMessages();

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
            ? t("canvas.workingInChatCheckTheConversationForApprovals")
            : t("canvas.processingLocallyWithFFmpegNoModelCall")
          : store.getSnapshot().serverRuns
            ? t("canvas.chatIsRunningThisWorkflowOfCompletedActive", {
                0: progress.completed,
                1: progress.total,
                2: progress.active.length,
              })
            : t("canvas.runningOfApprovalsAndLiveOutputAppearIn", {
                0: Math.min(progress.total, progress.completed + 1),
                1: progress.total,
              }))}
      {canRetry && (
        <Button
          size="xs"
          variant="outline"
          className="ml-2"
          onClick={() => void runner.retryIncomplete()}
        >
          {t("canvas.retryIncompleteSteps")}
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
  onLocate,
  onSelect,
}: {
  store: CanvasStore;
  selected: string[];
  onClose: () => void;
  onLocate: (id: string) => void;
  onSelect: (ids: string[]) => void;
  catalog?: ModelCatalog;
}) {
  const t = useMessages();

  const { runner, progress } = useWorkflow(store);
  const shared = useCanvas()?.shared;
  const prompt = useRef<HTMLTextAreaElement>(null);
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
  const media = state.role === "owner" && !shared;
  const generation = node.kind === "generation" ? node : undefined;
  const current = generation && currentVersion(document, generation);
  const depth = generation?.settings?.operation === "depth";
  const creative = !task && !depth;
  const model =
    generation && creative
      ? selectedModel(catalog, generation.modality, generation.settings)
      : undefined;
  const config =
    generation && model
      ? resultSettings(model, generation.modality, generation.settings, follow)
      : undefined;
  const cost =
    model && config?.estimated && model.estimated_credits != null
      ? Math.ceil(model.estimated_credits * config.estimated)
      : undefined;
  const active =
    progress.running && (progress.current === node.id || progress.active.includes(node.id));
  const busy = active || (participating && !!step);
  const branch = !!step?.agent_id && step.agent_id !== "/root";
  const local = task && task !== "agent";
  const queue = step?.agent_id ? progress.queues?.[step.agent_id]?.text : undefined;
  const stopping = progress.remoteStatus === "cancelling";
  const waiting =
    queue ||
    progress.remoteStatus === "queued" ||
    step?.status === "pending" ||
    step?.status === "queued";
  const error = step?.error || generation?.error;
  const action = error
    ? t("common.retry")
    : depth
      ? t("common.extractDepth")
      : task
        ? current
          ? t("common.runAgain")
          : local
            ? t("common.process")
            : t("common.runTask")
        : current
          ? t("common.regenerate")
          : t("common.generate");
  const invalid = !!(
    readonly ||
    progress.running ||
    !state.ready ||
    !generation?.prompt.trim() ||
    usage?.error ||
    follow?.pending ||
    follow?.error ||
    config?.invalidDuration ||
    config?.invalidSize ||
    (creative && (generation?.settings?.model !== undefined || (catalog && !model?.configured))) ||
    (task && !availableTasks(taskInputs(document, node.id)).includes(task)) ||
    (depth &&
      (inputs.length !== 1 ||
        !items.some((item) => item.id === inputs[0].source && canvasOutputType(item) === "video")))
  );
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
      aria-label={t("canvas.canvasProperties")}
      data-canvas-control
      className="absolute inset-x-3 bottom-16 z-30 flex max-h-[66%] flex-col overflow-hidden rounded border border-border bg-card shadow-lg @min-[760px]/canvas:static @min-[760px]/canvas:max-h-full @min-[760px]/canvas:w-72 @min-[900px]/canvas:w-[332px] @min-[760px]/canvas:shrink-0 @min-[760px]/canvas:rounded-none @min-[760px]/canvas:border-y-0 @min-[760px]/canvas:border-r-0 @min-[760px]/canvas:shadow-none"
    >
      <header className="flex h-10 shrink-0 items-center gap-1.5 border-b border-border px-3">
        <Icon className="size-4 text-primary" />
        <h3 className="min-w-0 flex-1 truncate text-xs font-medium">
          {node.kind === "generation"
            ? task
              ? tasks[task].title
              : depth
                ? t("common.videoDepth")
                : t("canvas.generation", { 0: displayName(node.modality) })
            : node.kind === "frame"
              ? t("common.frame")
              : t("common.referenceLabel")}
        </h3>
        <CloseButton size="icon-xs" aria-label={t("canvas.closeProperties")} onClick={onClose} />
      </header>
      <div className="min-h-0 overflow-y-auto overscroll-contain p-3 text-xs">
        {node.locked && (
          <p className="mb-3 rounded-md bg-muted p-2 text-muted-foreground">
            {t("canvas.lockedUnlockThisItemToEditItsProperties")}
          </p>
        )}
        {node.kind === "generation" && (
          <>
            <div className="space-y-3">
              {!local && !depth && (
                <div className="block font-medium">
                  {task ? t("common.instructions") : t("common.prompt")}
                  <CanvasTextarea
                    inputRef={prompt}
                    aria-label={t("canvas.propertiesPrompt")}
                    className="mt-1.5 min-h-20 resize-y text-xs font-normal leading-5"
                    disabled={readonly}
                    value={node.prompt}
                    onText={(prompt) => patch({ prompt })}
                    maxLength={20000}
                    placeholder={
                      task ? t("canvas.whatShouldTheAgentDo") : promptHints[node.modality]
                    }
                  />
                </div>
              )}
              <section aria-label={t("canvas.generationInputs")} className="space-y-2">
                <div className="flex items-center gap-2">
                  <h4 className="flex-1 font-medium">
                    {t("common.inputs")}{" "}
                    <span className="ml-1 text-muted-foreground">{inputs.length}</span>
                  </h4>
                  <CanvasMenu
                    label={t("canvas.chooseWorkflowInput")}
                    align="end"
                    trigger={
                      <Button
                        size="xs"
                        variant="ghost"
                        disabled={readonly || !candidates.length}
                        aria-label={t("canvas.addWorkflowInput")}
                      >
                        <Plus />
                        {t("common.add")}
                      </Button>
                    }
                  >
                    {candidates.map((item) => (
                      <CanvasMenuAction
                        key={item.id}
                        disabled={
                          readonly ||
                          usage?.blocked(item) ||
                          (depth && (inputs.length > 0 || canvasOutputType(item) !== "video"))
                        }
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

                {!inputs.length && (
                  <p className="rounded-lg border border-dashed border-border p-3 leading-5 text-muted-foreground">
                    {t("canvas.connectANoteReferenceOrPreviousStepTo")}
                  </p>
                )}
                <InspectorInputs
                  store={store}
                  node={node}
                  media={media}
                  onLocate={onLocate}
                  readonly={!!readonly}
                />
                <ReferenceMeter compact usage={usage} />
              </section>
              <fieldset
                disabled={readonly}
                className="min-w-0 space-y-3 border-t border-border pt-3"
              >
                {task ? (
                  <TaskControls
                    hideInputs
                    task={task}
                    node={node}
                    store={store}
                    disabled={!!readonly}
                    onReference={onLocate}
                  />
                ) : depth ? (
                  <>
                    <p className="text-caption text-muted-foreground">
                      {t("canvas.localVidDepthRequiresOneVideo")}
                    </p>
                    <DepthSettings
                      settings={node.settings ?? {}}
                      change={(settings) => patch({ settings })}
                    />
                  </>
                ) : (
                  <>
                    <CanvasCreativeSettings
                      inspectorFields={
                        <FollowFields
                          labeled
                          store={store}
                          nodeId={node.id}
                          follow={follow}
                          disabled={readonly}
                          change={(settings) => patch({ settings })}
                        />
                      }
                      follow={follow}
                      sessionId={store.sessionId}
                      modality={node.modality}
                      settings={node.settings}
                      onChange={(settings) => patch({ settings })}
                      disabled={readonly}
                      server={state.serverRuns && state.role === "owner"}
                    />
                    <details>
                      <CanvasSummary>{t("common.advanced")}</CanvasSummary>{" "}
                      <label className="block text-muted-foreground">
                        {t("common.output")}
                        <CanvasSelect
                          aria-label={t("canvas.generationOutputType")}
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
                            label: valueLabel(value),
                          }))}
                        />
                      </label>
                    </details>
                  </>
                )}
              </fieldset>
            </div>
            {active && task === "agent" && progress.taskTurn && (
              <TaskActivity sessionId={store.sessionId} turn={progress.taskTurn} />
            )}
            <InspectorResults store={store} node={node} media={media} readonly={!!readonly} />
            {node.status === "running" && !progress.running && (
              <p role="status" className="mt-3 text-muted-foreground">
                {state.serverRuns
                  ? t("canvas.refreshTheServerWorkflowStatusBeforeRetryingThis")
                  : t("canvas.thisSavedStepWasRunningInAnotherPage")}
              </p>
            )}
          </>
        )}
        {node.kind === "frame" && (
          <label className="block font-medium">
            {t("common.frameName")}
            <Input
              density="compact"
              aria-label={t("common.frameName")}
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
            <div className="mb-3 flex h-40 overflow-hidden rounded-lg bg-muted">
              <CanvasFile sessionId={store.sessionId} item={node} />
            </div>
            {media && <MediaDetails sessionId={store.sessionId} file={node.file} />}
            <p className="break-words font-medium">{node.file.name}</p>
            <p className="mt-1 text-caption uppercase text-muted-foreground">{node.file.mime}</p>
            <Button
              size="xs"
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
              {t("canvas.createVariantStep")}
            </Button>
            {(node.provenance || node.file.generation) && (
              <details className="mt-5 border-t border-border pt-3">
                <CanvasSummary>{t("canvas.sourcePrompt")}</CanvasSummary>
                <p className="mt-3 whitespace-pre-wrap break-words leading-5 text-muted-foreground">
                  {node.provenance?.prompt ??
                    node.file.generation?.prompt ??
                    t("canvas.promptUnavailable")}
                </p>
                <p className="mt-2 break-all text-caption text-muted-foreground">
                  {node.provenance?.parent_id
                    ? t("common.parent", { 0: node.provenance.parent_id })
                    : (node.file.generation?.tool ?? t("canvas.generatedResult"))}
                </p>
              </details>
            )}
          </>
        )}
      </div>
      {generation && media && (
        <footer className="mt-auto shrink-0 space-y-2 border-t border-border bg-card p-3 text-caption">
          {busy ? (
            <div className="flex items-center gap-2">
              <span role="status" className="min-w-0 flex-1 truncate text-primary">
                {stopping
                  ? t("common.stopping")
                  : waiting
                    ? queue || t("common.queued")
                    : task
                      ? t("common.processing")
                      : t("common.generating")}
              </span>
              <GenerationElapsed />
              <Button
                size="xs"
                variant="outline"
                disabled={stopping}
                onClick={() => void runner.cancel(branch ? node.id : undefined)}
              >
                <Square />
                {local
                  ? t("common.stopWaiting")
                  : task
                    ? t("common.stopTask")
                    : branch
                      ? t("common.stopBranch")
                      : t("common.stopWorkflow")}
              </Button>
            </div>
          ) : (
            <>
              {error && (
                <p className="max-h-16 overflow-y-auto break-words text-destructive">{error}</p>
              )}
              {!error && (
                <p className="text-muted-foreground">
                  {progress.running
                    ? t("canvas.anotherStepIsRunning")
                    : follow?.pending
                      ? t("canvas.readingReferences")
                      : cost !== undefined
                        ? t("canvas.credits", { cost })
                        : creative
                          ? t("canvas.runsInChatModelUsageApplies")
                          : local || depth
                            ? t("canvas.localProcessing")
                            : t("common.runsInChat")}
                </p>
              )}
              <div className="flex gap-2">
                {current && creative && (
                  <Button
                    variant="outline"
                    size="xs"
                    aria-label={t("canvas.reviseFromProperties")}
                    disabled={invalid || (!!current.file_id && !versionFile(document, current))}
                    onClick={() =>
                      void runner.run([node.id], { nodeId: node.id, versionId: current.id })
                    }
                  >
                    {t("common.revise")}
                  </Button>
                )}
                <Button
                  size="sm"
                  className="flex-1"
                  aria-label={t("canvas.fromProperties", { 0: action })}
                  disabled={invalid}
                  onClick={() => void runner.run([node.id])}
                >
                  {action}
                  <ArrowUpRight />
                </Button>
              </div>
            </>
          )}
        </footer>
      )}
    </aside>
  );
}
