import { ArrowUpRight, ChevronDown, ChevronRight, Flag, RotateCcw, Square } from "lucide-react";
import { useEffect, useId, useLayoutEffect, useRef, useState, useSyncExternalStore } from "react";
import { Markdown } from "@/components/markdown";
import { Button } from "@/components/ui/button";
import { fieldVariants } from "@/components/ui/field";
import { useSessionStreams } from "@/hooks/use-session-stream";
import { quantity, useMessages, valueLabel } from "@/i18n";
import { useCanvas } from "@/lib/canvas-context";
import {
  canvasReferenceLabel,
  chooseVersion,
  currentVersion,
  type CanvasGeneration as Generation,
  generationVersions,
  versionFile,
} from "@/lib/canvas-creative";
import { canvasRecoveryMessage } from "@/lib/canvas-resources";
import type { CanvasStore } from "@/lib/canvas-store";
import { availableTasks, taskInputs, taskOf } from "@/lib/canvas-tasks";
import { cn } from "@/lib/utils";
import { CanvasSummary } from "./canvas-fields";
import { CanvasFile } from "./canvas-file";
import { FollowFields, useCanvasFollow } from "./canvas-follow";
import {
  BlockedPreview,
  GenerationElapsed,
  GenerationGlow,
  OutputPreview,
  promptHints,
} from "./canvas-prompt";
import { taskIcons } from "./canvas-task-actions";
import { TaskActivity, TaskControls } from "./canvas-task-controls";
import { CanvasTextarea } from "./canvas-textarea";
import { CanvasVersionReview } from "./canvas-versions";

export function useGeneration(store: CanvasStore, node: Generation) {
  const t = useMessages();
  const runner = useSessionStreams().get(store.sessionId).canvasWorkflow;
  const progress = useSyncExternalStore(runner.subscribe, runner.getSnapshot);
  const shared = useCanvas()?.shared;
  const document = store.getSnapshot().document;
  const step = progress.steps.find((step) => step.node_id === node.id);
  const participating =
    progress.running &&
    (progress.steps.length
      ? !!step && !["completed", "reused", "cancelled", "failed", "blocked"].includes(step.status)
      : true);
  const readonly = store.getSnapshot().role === "viewer" || node.locked || participating;
  const canRun = store.getSnapshot().role === "owner" && !shared;
  const index = store.getOutputIndex();
  const versions = generationVersions(document, node, index);
  const current = currentVersion(document, node, versions);
  const file = versionFile(document, current, index);
  const task = taskOf(node);
  const local = task && task !== "agent";
  const inputs = task
    ? taskInputs(document, node.id)
    : (document.edges ?? [])
        .filter((edge) => edge.target === node.id)
        .flatMap((edge) => document.items.find((item) => item.id === edge.source) ?? []);
  const follow = useCanvasFollow(store, node.modality, node.settings, inputs, node.id);
  const running =
    progress.running && (progress.current === node.id || progress.active.includes(node.id));
  const branchStop = !!step && step.agent_id !== "/root";
  const stopLabel = local
    ? t("common.stopWaiting")
    : task
      ? t("common.stopTask")
      : branchStop
        ? t("canvas.stopThisBranch")
        : t("canvas.stopEntireWorkflow");
  return {
    runner,
    progress,
    shared,
    document,
    step,
    participating,
    readonly,
    canRun,
    versions,
    current,
    file,
    task,
    local,
    inputs,
    follow,
    running,
    branchStop,
    stopLabel,
  };
}

export function CanvasGeneration({
  store,
  node,
  selected,
  onReference,
  fitContent = false,
  editor,
}: {
  store: CanvasStore;
  node: Generation;
  selected: boolean;
  onReference: (id: string) => void;
  fitContent?: boolean;
  editor?: { open: boolean; change: (id?: string) => void };
}) {
  const t = useMessages();

  const {
    runner,
    progress,
    shared,
    document,
    step,
    participating,
    readonly,
    canRun,
    versions,
    current,
    file,
    task,
    local,
    inputs,
    follow,
    running,
    branchStop,
    stopLabel,
  } = useGeneration(store, node);
  const TaskIcon = task ? taskIcons[task] : undefined;
  const referenceLabels = inputs.map(canvasReferenceLabel);
  const prompt = useRef<HTMLTextAreaElement>(null);
  const controlsId = useId();
  const [detailsOpen, setDetailsOpen] = useState<boolean | null>(null);
  const expanded = editor ? editor.open : (detailsOpen ?? !current);
  const openEditor = editor ? () => editor.change(node.id) : undefined;
  const recovery = canvasRecoveryMessage(step?.error_code);
  const error = recovery ? t(recovery) : running && task ? undefined : step?.error || node.error;
  const depth = node.settings?.operation === "depth";
  const queue = step?.agent_id ? progress.queues?.[step.agent_id]?.text : undefined;
  const busy = running || (participating && !!step) || (!step && node.status === "running");
  const stopping = busy && progress.remoteStatus === "cancelling";
  const waiting =
    busy &&
    (queue ||
      progress.remoteStatus === "queued" ||
      step?.status === "pending" ||
      step?.status === "queued");
  const animating = busy && !waiting && !stopping;
  const review = step?.error_code?.startsWith("media_");
  const upstream = step?.error_code === "dependency_blocked";
  const previewReason = !current && !task && !busy && (review || upstream) ? error : undefined;
  const result = useRef<HTMLDivElement>(null);
  const lastVersion = useRef(current?.id);
  useLayoutEffect(() => {
    if (busy) return;
    if (current?.id && current.id !== lastVersion.current) {
      result.current?.classList.add("canvas-result-ready");
    }
    lastVersion.current = current?.id;
  }, [busy, current?.id]);
  const action = task
    ? current
      ? t("common.runAgain")
      : local
        ? t("common.process")
        : t("common.runTask")
    : depth
      ? t("common.extractDepth")
      : current
        ? t("canvas.generateAgain")
        : t("common.generate");
  const status = stopping
    ? t("common.stopping")
    : waiting
      ? (queue ?? t("common.queued"))
      : animating
        ? task
          ? local
            ? t("common.processing")
            : t("canvas.workingInChat")
          : depth
            ? t("canvas.extractingDepth")
            : t("common.generating")
        : review
          ? t("canvas.reviewBlocked")
          : upstream
            ? t("canvas.activityBlocked")
            : step?.status === "cancelled"
              ? t("canvas.branchStopped")
              : error
                ? task
                  ? t("common.taskFailed")
                  : t("canvas.generationFailed")
                : node.status === "stale"
                  ? t("canvas.directionChanged")
                  : current
                    ? t("canvas.versionOf", {
                        0: versions.findIndex((version) => version.id === current.id) + 1,
                        1: versions.length,
                      })
                    : task
                      ? t("common.readyToRun")
                      : t("canvas.readyToCreate");
  useEffect(() => {
    if (selected && !node.prompt) {
      setDetailsOpen(true);
    }
  }, [selected, node.prompt]);
  // Only a newly mounted, selected step should take keyboard focus.
  const focusOnMount = useRef(!editor && selected && !node.prompt);
  useEffect(() => {
    if (focusOnMount.current && expanded) {
      focusOnMount.current = false;
      prompt.current?.focus({ preventScroll: true });
    }
  }, [expanded]);
  const agent = task === "agent";
  const activity = agent && running ? progress.taskTurn : undefined;
  const markFinal = current && (
    <Button
      size="icon-xs"
      variant={node.final_version === current.id ? "secondary" : "ghost"}
      aria-label={t("canvas.markCurrentVersionFinal")}
      title={t("canvas.markCurrentVersionFinal")}
      aria-pressed={node.final_version === current.id}
      disabled={readonly || (!!current.file_id && !file)}
      onClick={() => store.change(chooseVersion(document, node.id, current.id, true))}
    >
      <Flag />
    </Button>
  );
  const output = (
    <>
      {activity ? (
        <TaskActivity sessionId={store.sessionId} turn={activity} embedded />
      ) : current ? (
        <div
          ref={result}
          onPointerUp={(event) => {
            if (
              !file &&
              openEditor &&
              event.button === 0 &&
              !event.shiftKey &&
              !window.getSelection()?.toString() &&
              !(event.target as HTMLElement).closest("a, button, input, textarea, select")
            )
              openEditor();
          }}
          onAnimationEnd={(event) => {
            if (event.animationName === "canvas-result-enter")
              event.currentTarget.classList.remove("canvas-result-ready");
          }}
          className={cn(
            "relative flex flex-col bg-card",
            fitContent
              ? "shrink-0"
              : agent
                ? "shrink-0 min-h-full"
                : "min-h-16 flex-1 overflow-auto",
          )}
        >
          {file ? (
            <CanvasFile
              sessionId={store.sessionId}
              item={file}
              fitContent={fitContent}
              onEditGeneration={openEditor}
            />
          ) : (
            <Markdown
              className="canvas-markdown p-2"
              content={current.text ?? t("canvas.theReferencedResultIsUnavailable")}
            />
          )}
          {animating && <GenerationGlow />}
          {current.id === node.final_version && (
            <span className="pointer-events-none absolute right-2 top-2 flex items-center gap-1 rounded bg-card px-2 py-1 text-caption text-primary">
              <Flag className="size-3" />
              {t("common.final")}
            </span>
          )}
        </div>
      ) : task && TaskIcon ? (
        <div className="relative mx-3 flex min-h-6 flex-1 items-center justify-center overflow-hidden rounded-lg bg-primary/5 text-primary">
          {animating && <GenerationGlow />}
          <div className="flex items-center gap-2 text-xs">
            <TaskIcon className="size-4" />
            {local ? t("canvas.noModelRequired") : t("canvas.useExistingInputs")}
          </div>
        </div>
      ) : previewReason ? (
        <BlockedPreview status={status} reason={previewReason} upstream={upstream} />
      ) : (
        <OutputPreview modality={node.modality} busy={animating} />
      )}
      {error && !previewReason && (
        <p
          role={upstream || step?.status === "cancelled" ? "status" : "alert"}
          className={cn(
            "shrink-0 px-3 py-1.5 text-xs leading-4 [overflow-wrap:anywhere]",
            upstream ? "text-muted-foreground" : "text-destructive",
            !agent && "max-h-12 overflow-auto",
          )}
        >
          {error}
        </p>
      )}
    </>
  );
  return (
    <div
      data-canvas-control
      className={cn(
        "flex min-h-0 min-w-0 max-w-full flex-col rounded-b",
        fitContent
          ? "shrink-0"
          : agent
            ? "flex-auto min-h-auto"
            : "flex-1 overflow-y-auto overscroll-contain",
      )}
    >
      {openEditor && !file && !current ? (
        <div className="relative flex min-h-0 flex-1 flex-col">
          {output}
          <button
            type="button"
            className="absolute inset-0 rounded-lg hover:bg-primary/5"
            aria-label={t("canvas.generationSettings")}
            onClick={openEditor}
          />
        </div>
      ) : agent ? (
        <div
          key={activity ?? current?.id}
          className={cn(
            "flex flex-col overflow-auto overscroll-contain",
            !fitContent && "min-h-20 flex-1 [contain:size]",
          )}
        >
          {output}
        </div>
      ) : (
        output
      )}
      {!editor && (
        <div
          id={controlsId}
          hidden={!expanded}
          className={cn(
            "min-w-0 max-w-full shrink-0 space-y-2 border-t bg-muted px-3 pt-2",
            !expanded && "hidden",
          )}
        >
          {task && (
            <TaskControls
              compactHint={agent}
              task={task}
              node={node}
              store={store}
              disabled={!!readonly}
              onReference={onReference}
            />
          )}
          {!task && inputs.length > 0 && (
            <details
              aria-label={t("canvas.creationReferences")}
              className="min-w-0 max-w-full text-caption text-muted-foreground"
            >
              <CanvasSummary
                className="min-w-0 gap-1 py-0 text-caption font-normal"
                title={referenceLabels.join("\n")}
              >
                <span className="min-w-0 truncate">
                  {quantity("canvas.referenceCount", inputs.length)} · {referenceLabels.join(", ")}
                </span>
              </CanvasSummary>
              <ol className="max-h-32 list-decimal space-y-0.5 overflow-y-auto overscroll-contain py-1 pl-5 [overflow-wrap:anywhere]">
                {inputs.map((item, index) => (
                  <li key={item.id}>
                    <Button
                      size="inline"
                      variant="link"
                      type="button"
                      aria-label={t("canvas.goToCard", { 0: referenceLabels[index] })}
                      title={t("common.goToCard")}
                      className="focus-visible:underline"
                      onClick={() => onReference(item.id)}
                    >
                      {referenceLabels[index]}
                    </Button>
                  </li>
                ))}
              </ol>
            </details>
          )}
          <FollowFields
            store={store}
            nodeId={node.id}
            follow={follow}
            disabled={readonly}
            change={(settings) =>
              store.edit(
                document.items.map((item) => (item.id === node.id ? { ...node, settings } : item)),
              )
            }
          />
          {!local && (
            <label
              htmlFor={`${controlsId}-prompt`}
              className={cn(
                fieldVariants({ density: "multiline" }),
                "block focus-within:outline-1 focus-within:-outline-offset-1 focus-within:outline-ring has-disabled:bg-muted has-disabled:text-muted-foreground",
              )}
            >
              <CanvasTextarea
                id={`${controlsId}-prompt`}
                variant="embedded"
                rows={3}
                inputRef={prompt}
                aria-label={
                  task ? t("canvas.agentTaskInstructions") : t("canvas.generationNodePrompt")
                }
                disabled={readonly}
                maxLength={20_000}
                value={node.prompt}
                placeholder={
                  task
                    ? t("canvas.whatShouldTheAgentDoWithTheseInputs")
                    : current
                      ? t("canvas.describeTheNextChange")
                      : promptHints[node.modality]
                }
                className="text-detail leading-5 focus-visible:outline-none"
                onText={(text) =>
                  store.edit(
                    document.items.map((item) =>
                      item.id === node.id && item.kind === "generation"
                        ? { ...item, prompt: text }
                        : item,
                    ),
                    `direction:${node.id}`,
                  )
                }
              />
            </label>
          )}
          {current && !depth && !task && (
            <div className="flex flex-wrap items-center gap-1">
              <Button
                size="xs"
                variant="outline"
                disabled={
                  !canRun ||
                  readonly ||
                  progress.running ||
                  !node.prompt.trim() ||
                  !!follow?.pending ||
                  !!follow?.error ||
                  (!!current.file_id && !file)
                }
                onClick={() =>
                  void runner.run([node.id], { nodeId: node.id, versionId: current.id })
                }
              >
                <RotateCcw />
                {t("common.revise")}
              </Button>
            </div>
          )}
          {shared && canRun === false && store.getSnapshot().role === "owner" && (
            <p className="text-caption text-muted-foreground">
              {t("canvas.openTheConversationToGenerateAndHandleApprovals")}
            </p>
          )}
        </div>
      )}
      <div
        className={cn(
          "flex shrink-0 flex-wrap items-center gap-1 rounded-b bg-muted px-3 py-2",
          (!expanded || editor) && "border-t",
        )}
      >
        <Button
          size="compact"
          variant="ghost"
          type="button"
          aria-label={
            expanded ? t("canvas.collapseGenerationControls") : t("canvas.expandGenerationControls")
          }
          aria-expanded={expanded}
          aria-controls={editor ? undefined : controlsId}
          title={
            expanded ? t("canvas.collapseGenerationControls") : t("canvas.expandGenerationControls")
          }
          className="flex min-w-8 flex-1 justify-start items-center gap-1 rounded px-0 text-left text-muted-foreground hover:text-foreground [@media(pointer:coarse)]:min-h-9"
          onClick={() =>
            editor ? editor.change(expanded ? undefined : node.id) : setDetailsOpen(!expanded)
          }
        >
          {expanded ? (
            <ChevronDown className="size-3 shrink-0" />
          ) : (
            <ChevronRight className="size-3 shrink-0" />
          )}
          <span
            role={previewReason ? undefined : "status"}
            className="truncate"
            title={previewReason ? undefined : status}
          >
            {previewReason ? t("canvas.generationSettings") : status}
            {(!expanded || editor) &&
              !busy &&
              follow &&
              (follow.error
                ? " · Check references"
                : follow.pending
                  ? " · Reading…"
                  : follow.fields.map((f) => ` · ${f.display}`).join(""))}
          </span>
          {busy && <GenerationElapsed />}
        </Button>
        {markFinal}
        {versions.length > 0 && (
          <CanvasVersionReview store={store} node={node} compact busy={participating} />
        )}
        {running ? (
          <Button
            size={expanded ? "compact" : "icon-compact"}
            variant="outline"
            aria-label={stopLabel}
            title={stopLabel}
            onClick={() => void runner.cancel(branchStop ? node.id : undefined)}
          >
            <Square />
            {expanded &&
              (task ? stopLabel : branchStop ? t("common.stopBranch") : t("common.stopWorkflow"))}
          </Button>
        ) : editor ? null : (
          <Button
            size={expanded ? "compact" : "icon-compact"}
            disabled={
              !canRun ||
              readonly ||
              progress.running ||
              !node.prompt.trim() ||
              !!follow?.pending ||
              !!follow?.error ||
              (!!task && !availableTasks(inputs).includes(task))
            }
            aria-label={
              task
                ? action
                : depth
                  ? t("canvas.runDepthExtraction")
                  : t("canvas.generate", { 0: valueLabel(node.modality) })
            }
            title={
              task
                ? action
                : depth
                  ? t("canvas.runDepthExtraction")
                  : current
                    ? t("canvas.generateAgain")
                    : t("common.generate")
            }
            onClick={() => void runner.run([node.id])}
          >
            {expanded && action}
            <ArrowUpRight />
          </Button>
        )}
      </div>
    </div>
  );
}
