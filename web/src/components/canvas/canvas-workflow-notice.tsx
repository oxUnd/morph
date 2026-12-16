import {
  ChevronDown,
  CircleAlert,
  CircleCheck,
  Clock3,
  Crosshair,
  LoaderCircle,
  MessageCircleQuestion,
  RotateCcw,
  Square,
} from "lucide-react";
import { useEffect, useId, useState, useSyncExternalStore } from "react";
import { Button } from "@/components/ui/button";
import { useSessionStreams } from "@/hooks/use-session-stream";
import { diagnostic, useMessages } from "@/i18n";
import { useCanvas } from "@/lib/canvas-context";
import { canvasInputLabel } from "@/lib/canvas-creative";
import { canRetryCanvasStep, canvasRecoveryMessages } from "@/lib/canvas-resources";
import type { CanvasStore } from "@/lib/canvas-store";
import { taskOf } from "@/lib/canvas-tasks";
import { cn } from "@/lib/utils";

function Elapsed({ start, end }: { start: number; end?: number }) {
  const t = useMessages();
  const [now, setNow] = useState(() => performance.now());
  useEffect(() => {
    if (end !== undefined) return;
    const timer = window.setInterval(() => setNow(performance.now()), 1000);
    return () => window.clearInterval(timer);
  }, [end]);
  const seconds = Math.max(0, Math.floor(((end ?? now) - start) / 1000));
  const pad = (n: number) => String(n).padStart(2, "0");
  return (
    <span
      title={t("canvas.elapsedTimeInThisViewIncludingQueueTime")}
      className="shrink-0 tabular-nums text-muted-foreground"
    >
      {pad(Math.floor(seconds / 60))}:{pad(seconds % 60)}
    </span>
  );
}

export function CanvasWorkflowNotice({
  store,
  onLocate,
}: {
  store: CanvasStore;
  onLocate: (id: string) => void;
}) {
  const t = useMessages();
  const stream = useSessionStreams().get(store.sessionId);
  const runner = stream.canvasWorkflow;
  const progress = useSyncExternalStore(runner.subscribe, runner.getSnapshot);
  const { running, remoteStatus, steps, active, completed, total, error, startedAt, finishedAt } =
    progress;
  const shared = useCanvas()?.shared;
  const state = store.getSnapshot();
  const owner = state.role === "owner" && !shared;
  const detailsId = useId();
  const [expandedRun, setExpandedRun] = useState<number | null>(null);
  const [expired, setExpired] = useState<number>();
  const pending = useSyncExternalStore(stream.subscribe, () => stream.getSnapshot().state.pending);
  useEffect(() => {
    if (finishedAt === undefined) return;
    const timer = window.setTimeout(
      () => setExpired(finishedAt),
      Math.max(0, finishedAt + 3000 - performance.now()),
    );
    return () => window.clearTimeout(timer);
  }, [finishedAt]);
  const cancelled = remoteStatus === "cancelled";
  const items = state.document.items;
  // Older boards and local tasks may have a saved failure but no server run.
  // Never attach those failures to another run or make them retry targets.
  const savedFailures: typeof steps =
    !running &&
    !remoteStatus &&
    !steps.length &&
    !progress.unconfirmedId &&
    (finishedAt === undefined || error)
      ? items.flatMap((item) =>
          item.kind === "generation" &&
          item.status === "failed" &&
          item.error &&
          (!error || item.error === error)
            ? [{ node_id: item.id, status: "failed", error: item.error }]
            : [],
        )
      : [];
  const failed = !!error || remoteStatus === "failed" || savedFailures.length > 0;
  const success =
    !running &&
    !failed &&
    !cancelled &&
    completed === total &&
    total > 0 &&
    finishedAt !== undefined;
  if (!running && !failed && (!success || finishedAt === expired)) return null;
  const node = items.find((i) => i.id === progress.current);
  const task = taskOf(node);
  const local = task && task !== "agent";
  const stopping = remoteStatus === "cancelling";
  const interaction =
    running &&
    !stopping &&
    !local &&
    pending.find(
      (p) =>
        p.turnId === progress.workflowTurn ||
        p.turnId === progress.taskTurn ||
        steps.some((s) => s.turn_id === p.turnId) ||
        (node?.kind === "generation" && p.turnId === node.run_turn_id),
    );
  const step = steps.find((s) => s.node_id === progress.current);
  const queue = step?.agent_id ? progress.queues?.[step.agent_id]?.text : undefined;
  const queued = remoteStatus === "queued" || step?.status === "queued" || !!queue;
  const multi = total > 1;
  const preparing = remoteStatus === "running" && !active.length;
  const canRetry = owner && !running && failed && steps.some(canRetryCanvasStep);
  const activity = () => {
    if (progress.unconfirmedId)
      return t(running ? "canvas.checkingSubmission" : "canvas.submissionUnconfirmed");
    if (success) return t("canvas.activityDone");
    if (cancelled) return t("canvas.workflowCancelled");
    if (stopping) return t("common.stopping");
    if (interaction)
      return interaction.kind === "ask_user"
        ? t("canvas.activityAnswer")
        : t("canvas.activityApproval");
    if (failed && !running && steps.some((s) => s.error_code?.startsWith("media_")))
      return t("canvas.reviewBlocked");
    if (failed) return t(running ? "canvas.activityWarning" : "canvas.activityFailed");
    if (step?.verify_until && running) return t("canvas.verifyingOutput");
    if (queued) return t("common.queuedLabel");
    if (preparing) return t("canvas.activityReady");
    if (multi || node?.kind !== "generation") return t("canvas.activityRun");
    if (task) return t(local ? "common.processing" : "canvas.workingInChat");
    if (node.settings?.operation === "depth") return t("canvas.activityDepth");
    return t(
      (
        {
          image: "canvas.activityImage",
          video: "canvas.activityVideo",
          audio: "canvas.activityAudio",
          text: "canvas.activityText",
        } as const
      )[node.modality],
    );
  };
  const label = activity();
  const Icon = success
    ? CircleCheck
    : interaction
      ? MessageCircleQuestion
      : failed
        ? CircleAlert
        : queued
          ? Clock3
          : LoaderCircle;
  const rows = steps.length
    ? steps
    : node
      ? [{ node_id: node.id, status: queued ? "queued" : "running" }]
      : savedFailures;
  const hasDetails = !!error || rows.length > 0;
  const expanded = hasDetails && expandedRun === (startedAt ?? -1);
  // Chat can finish with a run diagnostic and only a status on unfinished steps.
  const runError = error && !rows.some((row) => row.error === error) ? error : null;
  const failures = runError && !running ? rows.filter((row) => row.status === "failed") : [];
  const errorOwner =
    failures.length === 1 && !failures[0].error && !failures[0].error_code
      ? failures[0]
      : undefined;
  const failureMessages = {
    ...canvasRecoveryMessages,
    permission_denied: "canvas.failurePermission",
    generation_failed: "canvas.failureGeneration",
    dependency_failed: "canvas.failureDependency",
    output_timeout: "canvas.failureTimeout",
    output_missing: "canvas.failureOutput",
    inputs_changed: "canvas.failureChanged",
    turn_stopped: "canvas.failureStopped",
  } as const;
  const statuses = {
    completed: "common.completed",
    reused: "canvas.activityReused",
    pending: "common.pending",
    blocked: "canvas.activityBlocked",
    starting: "common.startingLabel",
    running: "common.running",
    queued: "common.queuedLabel",
    failed: "common.failed",
    cancelled: "common.cancelled",
  } as const;
  return (
    <div data-canvas-control data-workflow-notice="" className="text-xs">
      <div className="flex min-h-9 items-center gap-2 px-2.5">
        <button
          type="button"
          className="flex min-w-0 flex-1 items-center gap-1.5 rounded-md py-1 text-left font-medium enabled:hover:text-primary"
          disabled={!hasDetails}
          aria-expanded={hasDetails ? expanded : undefined}
          aria-controls={expanded ? detailsId : undefined}
          aria-label={label}
          title={hasDetails ? t("canvas.activityDetails") : undefined}
          onClick={() => setExpandedRun(expanded ? null : (startedAt ?? -1))}
        >
          <Icon
            aria-hidden
            className={cn(
              "size-4 shrink-0 text-primary",
              Icon === LoaderCircle && "motion-safe:animate-spin",
              failed && "text-destructive",
              interaction && "text-warning motion-safe:animate-pulse",
            )}
          />
          <span
            role={failed ? "alert" : "status"}
            className={cn(
              "truncate",
              running &&
                !multi &&
                !failed &&
                !interaction &&
                !stopping &&
                !queued &&
                "working-label",
            )}
          >
            {label}
          </span>
          {hasDetails && (
            <ChevronDown
              className={cn(
                "size-3 shrink-0 text-muted-foreground transition-transform",
                expanded && "rotate-180",
              )}
            />
          )}
        </button>
        {multi && (
          <div className="flex shrink-0 items-center gap-2 tabular-nums text-muted-foreground">
            <progress
              className="hidden h-1.5 w-16 overflow-hidden rounded-full bg-muted accent-primary @min-[540px]/canvas:block [&::-webkit-progress-bar]:bg-muted [&::-webkit-progress-value]:rounded-full [&::-webkit-progress-value]:bg-primary"
              aria-label={t("common.completed")}
              value={completed}
              max={total}
            />
            <span>
              {completed}/{total}
            </span>
          </div>
        )}
        {startedAt !== undefined && !interaction && !failed && (
          <Elapsed key={startedAt} start={startedAt} end={finishedAt} />
        )}
        {canRetry && (
          <Button
            variant="outline"
            size="compact"
            aria-label={t("canvas.retryIncompleteSteps")}
            onClick={() => void runner.retryIncomplete()}
          >
            <RotateCcw />
            {t("common.retry")}
          </Button>
        )}
        {running && owner && (
          <div className="border-l border-border pl-1.5">
            <Button
              size="icon-xs"
              variant="ghost"
              disabled={stopping}
              aria-label={t(local ? "common.stopWaiting" : "common.stopWorkflow")}
              title={t(local ? "common.stopWaiting" : "common.stopWorkflow")}
              onClick={() => void runner.cancel()}
            >
              <Square />
            </Button>
          </div>
        )}
      </div>
      {expanded && (
        <div id={detailsId} className="w-80 max-w-full border-t border-border p-1.5">
          {runError && !errorOwner && (
            <p className="mb-1 border-b border-border px-2 pb-2 pt-1 leading-relaxed text-destructive">
              {diagnostic(runError)}
            </p>
          )}
          {rows.map((row, index) => {
            const item = items.find((i) => i.id === row.node_id);
            const name = item ? canvasInputLabel(item) : row.node_id;
            const upstream = row.error_code === "dependency_blocked";
            const review = row.error_code?.startsWith("media_");
            const statusId = `${detailsId}-status-${index}`;
            const reasonId = `${detailsId}-reason-${index}`;
            const detail =
              row.error ||
              (row === errorOwner ? runError : null) ||
              (row.status === "failed" && item?.kind === "generation" && item.status === "failed"
                ? item.error
                : null);
            const reason =
              row.error_code && Object.hasOwn(failureMessages, row.error_code)
                ? t(failureMessages[row.error_code as keyof typeof failureMessages])
                : detail
                  ? diagnostic(detail)
                  : row === step && queue;
            return (
              <div key={row.node_id}>
                <button
                  type="button"
                  aria-label={t("canvas.activityLocate", { 0: name })}
                  aria-describedby={reason ? `${statusId} ${reasonId}` : statusId}
                  title={name}
                  disabled={!item}
                  className="grid w-full grid-cols-[auto_minmax(0,1fr)_auto] items-center gap-x-2 gap-y-1 rounded-md px-2 py-1.5 text-left enabled:cursor-pointer enabled:hover:bg-muted"
                  onClick={() => {
                    onLocate(row.node_id);
                    setExpandedRun(null);
                  }}
                >
                  <Crosshair aria-hidden className="size-3.5 text-primary" />
                  <span className="truncate font-medium">{name}</span>
                  <span
                    id={statusId}
                    className={cn(
                      "text-caption",
                      !upstream && (review || row.status === "failed")
                        ? "text-destructive"
                        : "text-muted-foreground",
                    )}
                  >
                    {review
                      ? t("canvas.reviewBlocked")
                      : upstream
                        ? t("canvas.activityBlocked")
                        : row.verify_until && row.status === "running"
                          ? t("canvas.verifyingOutput")
                          : Object.hasOwn(statuses, row.status)
                            ? t(statuses[row.status as keyof typeof statuses])
                            : row.status}
                  </span>
                  {reason && (
                    <span
                      id={reasonId}
                      className={cn(
                        "col-start-2 col-end-4 border-l-2 pl-2 leading-relaxed text-muted-foreground",
                        !upstream && row.status === "failed"
                          ? "border-destructive/30"
                          : "border-border",
                      )}
                    >
                      {reason}
                    </span>
                  )}
                </button>
                {canRetry &&
                  multi &&
                  item &&
                  canRetryCanvasStep(row) &&
                  ["failed", "cancelled"].includes(row.status) && (
                    <Button
                      variant="ghost"
                      size="compact"
                      className="ml-5 text-primary"
                      aria-label={t("canvas.retryBranch", { 0: name })}
                      onClick={() => void runner.retryIncomplete(row.node_id)}
                    >
                      {t("canvas.retryOnlyBranch")}
                    </Button>
                  )}
              </div>
            );
          })}
        </div>
      )}
    </div>
  );
}
