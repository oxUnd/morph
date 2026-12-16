import { ChevronDown, ChevronRight, Flag, Square } from "lucide-react";
import { useLayoutEffect, useRef, useSyncExternalStore } from "react";
import { Markdown } from "@/components/markdown";
import { Button } from "@/components/ui/button";
import { useSessionStreams } from "@/hooks/use-session-stream";
import { useMessages } from "@/i18n";
import { useCanvas } from "@/lib/canvas-context";
import {
  chooseVersion,
  currentVersion,
  type CanvasGeneration as Generation,
  generationVersions,
  versionFile,
} from "@/lib/canvas-creative";
import type { CanvasStore } from "@/lib/canvas-store";
import { taskInputs, taskOf } from "@/lib/canvas-tasks";
import { cn } from "@/lib/utils";
import { CanvasFile } from "./canvas-file";
import { useCanvasFollow } from "./canvas-follow";
import { GenerationElapsed, GenerationGlow, OutputPreview } from "./canvas-prompt";
import { taskIcons } from "./canvas-task-actions";
import { TaskActivity } from "./canvas-task-controls";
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
  fitContent = false,
  editor,
}: {
  store: CanvasStore;
  node: Generation;
  fitContent?: boolean;
  editor?: { open: boolean; change: (id?: string) => void };
}) {
  const t = useMessages();

  const {
    runner,
    progress,
    document,
    step,
    participating,
    readonly,
    versions,
    current,
    file,
    task,
    local,
    follow,
    running,
    branchStop,
    stopLabel,
  } = useGeneration(store, node);
  const TaskIcon = task ? taskIcons[task] : undefined;
  const expanded = !!editor?.open;
  const openEditor = editor ? () => editor.change(node.id) : undefined;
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
  const result = useRef<HTMLDivElement>(null);
  const lastVersion = useRef(current?.id);
  useLayoutEffect(() => {
    if (busy) return;
    if (current?.id && current.id !== lastVersion.current) {
      result.current?.classList.add("canvas-result-ready");
    }
    lastVersion.current = current?.id;
  }, [busy, current?.id]);
  // A failed branch can leave its previous result marked stale by an upstream change.
  const failed = step?.status === "failed" || step?.status === "blocked";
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
        : step?.status === "cancelled"
          ? t("canvas.branchStopped")
          : node.status === "stale" && !failed
            ? t("canvas.directionChanged")
            : current
              ? t("canvas.versionOf", {
                  0: versions.findIndex((version) => version.id === current.id) + 1,
                  1: versions.length,
                })
              : task
                ? t("common.readyToRun")
                : t("canvas.readyToCreate");
  const agent = task === "agent";
  const activity = agent && running ? progress.taskTurn : undefined;
  const summary = (
    <>
      <span role="status" className="truncate" title={status}>
        {status}
        {!busy &&
          follow &&
          !follow.error &&
          (follow.pending ? " · Reading…" : follow.fields.map((f) => ` · ${f.display}`).join(""))}
      </span>
      {busy && <GenerationElapsed />}
    </>
  );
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
      ) : (
        <OutputPreview modality={node.modality} busy={animating} />
      )}
    </>
  );
  return (
    <div
      data-canvas-control
      className={cn(
        "flex min-h-0 min-w-0 max-w-full flex-col rounded-b",
        fitContent ? "shrink-0" : agent ? "flex-1" : "flex-1 overflow-y-auto overscroll-contain",
      )}
    >
      {openEditor && !file && !current && !activity ? (
        <div className="relative flex min-h-0 flex-1 flex-col">
          {output}
          <button
            type="button"
            data-canvas-pan
            className="absolute inset-0 rounded-lg hover:bg-primary/5"
            aria-label={agent ? t("canvas.agentTaskInstructions") : t("canvas.generationSettings")}
            onClick={openEditor}
          />
        </div>
      ) : agent ? (
        <div
          key={activity ?? current?.id}
          className={cn(
            "flex flex-col overflow-auto overscroll-contain",
            !fitContent && "min-h-0 flex-1",
          )}
        >
          {output}
        </div>
      ) : (
        output
      )}
      <div className="flex shrink-0 flex-wrap items-center gap-1 rounded-b border-t bg-muted px-3 py-2">
        {editor ? (
          <Button
            size="compact"
            variant="ghost"
            type="button"
            aria-label={
              expanded
                ? t("canvas.collapseGenerationControls")
                : t("canvas.expandGenerationControls")
            }
            aria-expanded={expanded}
            title={
              expanded
                ? t("canvas.collapseGenerationControls")
                : t("canvas.expandGenerationControls")
            }
            className="flex min-w-8 flex-1 justify-start items-center gap-1 rounded px-0 text-left text-muted-foreground hover:text-foreground [@media(pointer:coarse)]:min-h-9"
            onClick={() => editor.change(expanded ? undefined : node.id)}
          >
            {expanded ? (
              <ChevronDown className="size-3 shrink-0" />
            ) : (
              <ChevronRight className="size-3 shrink-0" />
            )}
            {summary}
          </Button>
        ) : (
          <div className="flex min-w-0 flex-1 items-center gap-1 text-caption text-muted-foreground">
            {summary}
          </div>
        )}
        {markFinal}
        {versions.length > 0 && (
          <CanvasVersionReview store={store} node={node} compact busy={participating} />
        )}
        {running && (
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
        )}
      </div>
    </div>
  );
}
