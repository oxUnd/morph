import * as Collapsible from "@radix-ui/react-collapsible";
import { ChevronRight } from "lucide-react";
import { type ReactNode, useEffect, useMemo, useState } from "react";
import { useMessages } from "@/i18n";
import { type ProcessGroup, processDuration } from "@/lib/process-presentation";
import { currentToolActivity } from "@/lib/tool-activity";
import { isPlanTool, type TranscriptRow } from "@/lib/tool-presentation";
import { cn } from "@/lib/utils";
import { ToolActivityPreview } from "./tool-activity-preview";
import { ToolCallCard } from "./tool-call-card";

export function ExecutionProcess({
  group,
  working,
  onInspect,
  renderRecord,
}: {
  group: ProcessGroup;
  working: boolean;
  onInspect: () => void;
  renderRecord: (row: Exclude<TranscriptRow, { kind: "tool_run" }>) => ReactNode;
}) {
  const t = useMessages();

  // Keep inspected tools mounted across toggles, but avoid building every
  // tool card in the history before the user first opens its process.
  const [open, setOpen] = useState<boolean>();
  const [now, setNow] = useState(Date.now);
  const records = group.rows.filter(
    (row) =>
      row.kind !== "plan" &&
      !((row.kind === "reasoning" || row.kind === "reflection") && !row.text.trim()) &&
      !(row.kind === "tool_run" && isPlanTool(row.tool)),
  );
  const planOnly =
    !records.length &&
    group.rows.some(
      (row) => row.kind === "plan" || (row.kind === "tool_run" && isPlanTool(row.tool)),
    );
  const active = working;
  const activity = useMemo(
    () => (active && !open ? currentToolActivity(group.rows) : undefined),
    [active, open, group.rows],
  );
  useEffect(() => {
    if (!active) return;
    setNow(Date.now());
    const timer = window.setInterval(() => setNow(Date.now()), 1000);
    return () => window.clearInterval(timer);
  }, [active]);
  const seconds = processDuration(group, active ? now : undefined);
  const label = active
    ? t("common.workingWithValue", {
        0: seconds === undefined ? "…" : ` ${t("common.shortSeconds", { s: seconds })}`,
      })
    : seconds === undefined
      ? t("common.process")
      : t("common.tookS", { 0: seconds });
  if (planOnly && !active) return null;
  return (
    <Collapsible.Root
      open={open ?? false}
      onOpenChange={(value) => {
        if (value) onInspect();
        setOpen(value);
      }}
      className="min-w-0"
      data-execution-process={group.id}
    >
      <Collapsible.Trigger asChild>
        <button
          type="button"
          aria-label={t("chat.executionProcess", { 0: label })}
          className="inline-flex min-h-8 items-center gap-1 rounded py-1 text-sm leading-6 text-muted-foreground hover:text-foreground"
        >
          <span className={cn("tabular-nums", active && "working-label")}>{label}</span>
          <ChevronRight aria-hidden="true" className={cn("size-4", open && "rotate-90")} />
        </button>
      </Collapsible.Trigger>
      {activity && (
        <ToolActivityPreview
          activity={activity}
          now={now}
          onExpand={() => {
            onInspect();
            setOpen(true);
          }}
        />
      )}
      {open !== undefined && (
        <Collapsible.Content forceMount hidden={!open} className="min-w-0 pt-1">
          {records.map((row) =>
            row.kind === "tool_run" ? (
              <ToolCallCard key={row.id} run={row} onInspect={onInspect} />
            ) : (
              renderRecord(row)
            ),
          )}
          {!records.length && (
            <p className="py-2 text-xs text-muted-foreground">
              {active ? t("chat.waitingForToolOutput") : t("chat.noToolCalls")}
            </p>
          )}
        </Collapsible.Content>
      )}
    </Collapsible.Root>
  );
}
