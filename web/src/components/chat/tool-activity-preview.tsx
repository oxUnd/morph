import { ChevronRight, CircleAlert, CircleCheck, CircleDot, CircleMinus } from "lucide-react";
import { useEffect, useLayoutEffect, useRef, useState } from "react";
import { useMessages } from "@/i18n";
import type { ToolActivity } from "@/lib/tool-activity";
import { cn } from "@/lib/utils";

const statusPresentation = {
  running: {
    icon: CircleDot,
    label: "common.running",
    color: "text-primary",
    badge: "bg-primary/10",
  },
  done: { icon: CircleCheck, label: "common.done", color: "text-success", badge: "bg-success/10" },
  error: {
    icon: CircleAlert,
    label: "common.failed",
    color: "text-destructive",
    badge: "bg-destructive/10",
  },
  stopped: {
    icon: CircleMinus,
    label: "common.stopped",
    color: "text-muted-foreground",
    badge: "bg-muted",
  },
} as const;

function ActivityBlock({ activity }: { activity: ToolActivity }) {
  const t = useMessages();
  const status = statusPresentation[activity.status];
  const Icon = status.icon;
  return (
    <>
      <div className="flex min-w-0 items-center gap-2">
        <Icon aria-hidden="true" className={cn("size-3.5 shrink-0", status.color)} />
        <span
          className="min-w-0 max-w-[50%] truncate font-medium text-foreground"
          title={activity.name}
        >
          {activity.name}
        </span>
        <span
          role="status"
          className={cn(
            "shrink-0 rounded px-1.5 text-caption font-medium leading-5",
            status.color,
            status.badge,
          )}
        >
          {t(status.label)}
        </span>
        {activity.detail && (
          <span className="min-w-0 flex-1 truncate text-muted-foreground" title={activity.detail}>
            {activity.detail}
          </span>
        )}
        {activity.additionalRunning > 0 && (
          <span className="ml-auto shrink-0 text-caption text-muted-foreground">
            +{activity.additionalRunning} {t("common.runningLabel")}
          </span>
        )}
        <ChevronRight
          aria-hidden="true"
          className="ml-auto size-3.5 shrink-0 text-muted-foreground"
        />
      </div>
      {activity.output && (
        <div
          className="mt-0.5 truncate pl-5 text-caption leading-5 text-muted-foreground"
          title={activity.output}
        >
          {activity.output}
        </div>
      )}
    </>
  );
}

export function ToolActivityPreview({
  activity,
  onExpand,
}: {
  activity: ToolActivity;
  onExpand: () => void;
}) {
  const t = useMessages();
  const latest = useRef(activity);
  const [outgoing, setOutgoing] = useState<ToolActivity>();
  useLayoutEffect(() => {
    if (latest.current.id !== activity.id) setOutgoing(latest.current);
    latest.current = activity;
  }, [activity]);
  useEffect(() => {
    if (!outgoing) return;
    // Reduced motion and interrupted animations also release the outgoing snapshot.
    const timer = window.setTimeout(() => setOutgoing(undefined), 260);
    return () => window.clearTimeout(timer);
  }, [outgoing]);
  return (
    <section
      aria-label={t("chat.toolActivityPreview")}
      className="tool-activity-preview min-w-0 pb-1 text-xs leading-6"
    >
      <button
        type="button"
        aria-label={t("chat.expandToolActivity")}
        className="grid w-full min-w-0 overflow-hidden rounded-md border border-border/80 bg-muted/40 px-3 py-1.5 text-left transition-colors hover:bg-muted/80 focus-visible:bg-muted/80"
        onClick={onExpand}
      >
        {outgoing && (
          <div
            key={`outgoing-${outgoing.id}`}
            aria-hidden="true"
            className="tool-activity-exit pointer-events-none col-start-1 row-start-1 min-w-0"
          >
            <ActivityBlock activity={outgoing} />
          </div>
        )}
        <div
          key={activity.id}
          className={cn("col-start-1 row-start-1 min-w-0", outgoing && "tool-activity-enter")}
          onAnimationEnd={(event) => {
            if (event.target === event.currentTarget) setOutgoing(undefined);
          }}
        >
          <ActivityBlock activity={activity} />
        </div>
      </button>
    </section>
  );
}
