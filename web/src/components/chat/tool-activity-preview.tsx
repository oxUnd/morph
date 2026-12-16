import { Check, ChevronRight, CircleAlert, CircleMinus, Loader2 } from "lucide-react";
import { useState } from "react";
import { msg, useMessages } from "@/i18n";
import { processDuration } from "@/lib/process-presentation";
import type { ToolActivity, ToolActivityStep } from "@/lib/tool-activity";
import { cn } from "@/lib/utils";

const statusPresentation = {
  running: {
    icon: Loader2,
    get label() {
      return msg("common.running");
    },
    color: "text-primary motion-safe:animate-spin",
  },
  done: {
    icon: Check,
    get label() {
      return msg("common.done");
    },
    color: "text-success",
  },
  error: {
    icon: CircleAlert,
    get label() {
      return msg("common.failed");
    },
    color: "text-destructive",
  },
  stopped: {
    icon: CircleMinus,
    get label() {
      return msg("common.stopped");
    },
    color: "text-muted-foreground",
  },
} as const;

function ActivityRow({
  step,
  now,
  previous = false,
  entering = false,
  additionalRunning = 0,
}: {
  step: ToolActivityStep;
  now: number;
  previous?: boolean;
  entering?: boolean;
  additionalRunning?: number;
}) {
  const t = useMessages();

  const { icon: Icon, label, color } = statusPresentation[step.status];
  const seconds = processDuration(step, step.status === "running" ? now : undefined);
  const showDetail = step.detail && (!previous || !step.output);
  return (
    <span
      className={cn(
        "relative flex h-7 min-w-0 items-center gap-2 text-muted-foreground",
        previous
          ? "text-detail after:absolute after:left-[7px] after:top-[23px] after:h-2.5 after:w-px after:bg-border"
          : "text-sm",
        entering && "tool-activity-enter",
      )}
      title={[label, step.name, step.detail, step.output].filter(Boolean).join(" · ")}
    >
      <Icon aria-hidden="true" className={cn("size-4 shrink-0", color)} />
      <span role="status" className="sr-only">
        {label}
      </span>
      <span
        className={cn(
          "max-w-[40%] shrink-0 truncate motion-safe:transition-colors motion-safe:duration-200",
          !previous && "text-foreground",
          step.status === "error" && "text-destructive",
        )}
      >
        {step.name}
      </span>
      {showDetail && (
        <span
          className={cn("min-w-0 truncate text-muted-foreground", step.output && "max-w-[30%]")}
        >
          {step.detail}
        </span>
      )}
      {step.output && <span className="min-w-0 truncate text-muted-foreground">{step.output}</span>}
      {seconds !== undefined && (
        <span className="shrink-0 text-xs tabular-nums">
          {seconds}
          {t("common.s")}
        </span>
      )}
      {additionalRunning > 0 && (
        <span className="shrink-0 text-caption">
          +{additionalRunning}
          <span className="sr-only @min-[360px]/activity:not-sr-only">
            {" "}
            {t("common.runningLabel")}
          </span>
        </span>
      )}
      {!previous && <ChevronRight aria-hidden="true" className="size-3.5 shrink-0" />}
    </span>
  );
}

export function ToolActivityPreview({
  activity,
  now,
  onExpand,
}: {
  activity: ToolActivity;
  now: number;
  onExpand: () => void;
}) {
  const t = useMessages();

  // Opening a collapsed process again should not replay the latest transition.
  const [initialId] = useState(activity.id);
  const previous = activity.previous;
  return (
    <section
      aria-label={t("chat.toolActivityPreview")}
      className="@container/activity min-w-0 pb-1"
    >
      <button
        type="button"
        aria-label={t("chat.expandToolActivity")}
        className="flex w-full min-w-0 flex-col gap-0.5 rounded text-left hover:bg-muted/40"
        onClick={onExpand}
      >
        {previous && <ActivityRow key={previous.id} step={previous} previous now={now} />}
        <ActivityRow
          key={activity.id}
          step={activity}
          now={now}
          entering={activity.id !== initialId}
          additionalRunning={Math.max(
            0,
            activity.additionalRunning - Number(previous?.status === "running"),
          )}
        />
      </button>
    </section>
  );
}
