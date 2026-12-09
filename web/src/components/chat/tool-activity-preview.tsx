import { useEffect, useLayoutEffect, useRef, useState } from "react";
import type { ToolActivity } from "@/lib/tool-activity";
import { cn } from "@/lib/utils";

function ActivityBlock({ activity }: { activity: ToolActivity }) {
  return (
    <>
      <div className="flex min-w-0 items-baseline gap-2">
        <span className="max-w-[50%] shrink-0 truncate text-primary" title={activity.name}>
          {activity.name}
        </span>
        {activity.detail && (
          <span
            className={cn(
              "min-w-0 flex-1 truncate",
              activity.output ? "text-muted-foreground" : "text-foreground",
            )}
            title={activity.detail}
          >
            {activity.detail}
          </span>
        )}
        {activity.additionalRunning > 0 && (
          <span className="ml-auto shrink-0 text-[11px] text-muted-foreground">
            +{activity.additionalRunning} running
          </span>
        )}
      </div>
      {activity.output && (
        <div className="truncate text-foreground" title={activity.output}>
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
      aria-label="Tool activity preview"
      className="tool-activity-preview min-w-0 pb-1 text-xs leading-6"
    >
      <button
        type="button"
        aria-label="Expand tool activity"
        className="grid w-full min-w-0 overflow-hidden rounded text-left"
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
