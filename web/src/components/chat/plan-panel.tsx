import { Check, ChevronDown, Circle, ListTodo, Loader2, Minus, TriangleAlert } from "lucide-react";
import { useId, useState } from "react";
import { NativeSelect } from "@/components/ui/native-select";
import { msg, useMessages } from "@/i18n";
import type { PlanState, PlanStepStatus } from "@/lib/plan-state";
import { cn } from "@/lib/utils";

const statusLabels: Record<PlanStepStatus, string> = {
  get pending() {
    return msg("common.pending");
  },
  get in_progress() {
    return msg("common.inProgress");
  },
  get completed() {
    return msg("common.completed");
  },
  get failed() {
    return msg("common.failed");
  },
  get skipped() {
    return msg("common.skipped");
  },
};

export function PlanPanel({
  state,
  defaultOpen = true,
  collapsed = false,
  onInspect,
}: {
  state: PlanState | null;
  defaultOpen?: boolean;
  collapsed?: boolean;
  onInspect?: () => void;
}) {
  const t = useMessages();

  const [expanded, setExpanded] = useState(defaultOpen);
  const open = expanded && !collapsed;
  const [selection, setSelection] = useState<string | null>(null);
  const id = useId();
  const plans = state?.plans ?? [];
  const plan =
    plans.find((entry) => entry.id === selection) ??
    plans.find((entry) => entry.id === state?.selectedPlanId) ??
    plans.find((entry) => entry.steps.some((step) => step.status === "in_progress")) ??
    plans[0];
  if (!plan) return null;
  const completed = plan.steps.filter((step) => step.status === "completed").length;
  const current = plan.steps.find((step) => step.status === "in_progress");
  const explanation = (plan.id === state?.selectedPlanId ? state?.explanation : "") || plan.goal;
  return (
    <aside
      aria-label={t("common.sessionPlan")}
      className={cn(
        "pointer-events-auto max-w-sm overflow-hidden rounded-xl bg-card shadow-md",
        open ? "w-full" : "w-auto",
      )}
    >
      <button
        type="button"
        aria-label={t("chat.planOfTasksCompleted", { 0: completed, 1: plan.steps.length })}
        aria-expanded={open}
        aria-controls={id}
        className={cn(
          "flex w-full items-center gap-2 text-left text-xs outline-none hover:bg-muted/50 focus-visible:ring-2 focus-visible:ring-inset focus-visible:ring-ring",
          "rounded-xl px-3 py-2.5",
        )}
        onClick={() => {
          if (!open) onInspect?.();
          setExpanded(!open);
        }}
      >
        <ListTodo className="size-4 shrink-0 text-primary" />
        <span className="flex-1 font-medium">{t("common.plan")}</span>
        <span className="tabular-nums text-muted-foreground">
          {completed}/{plan.steps.length}
        </span>
        <ChevronDown className={cn("size-3.5 text-muted-foreground", !open && "-rotate-90")} />
      </button>
      <p role="status" className="sr-only">
        {completed} {t("common.of")} {plan.steps.length} {t("chat.tasksCompleted")}
        {current ? ` In progress: ${current.description}` : ""}
      </p>
      <section
        id={id}
        hidden={!open}
        aria-label={t("common.planDetails")}
        // biome-ignore lint/a11y/noNoninteractiveTabindex: the bounded plan reader needs keyboard scrolling
        tabIndex={0}
        className="max-h-[min(28dvh,15rem)] overflow-y-auto overscroll-contain pt-1 outline-none focus-visible:ring-2 focus-visible:ring-inset focus-visible:ring-ring"
      >
        {plans.length > 1 && (
          <div className="px-3 pb-2">
            <NativeSelect
              aria-label={t("common.choosePlan")}
              value={plan.id}
              onChange={(event) => setSelection(event.target.value)}
              density="compact"
              className="w-full"
            >
              {plans.map((entry) => (
                <option key={entry.id} value={entry.id}>
                  {entry.name === "Task plan" ? t("common.taskPlan") : entry.name}
                </option>
              ))}
            </NativeSelect>
          </div>
        )}
        {explanation && (
          <p className="break-words px-3 pb-2 text-xs text-muted-foreground">{explanation}</p>
        )}
        <ol aria-label={t("common.planTasks")} className="space-y-2 px-3 pb-3">
          {plan.steps.map((step) => {
            const Icon =
              step.status === "completed"
                ? Check
                : step.status === "in_progress"
                  ? Loader2
                  : step.status === "failed"
                    ? TriangleAlert
                    : step.status === "skipped"
                      ? Minus
                      : Circle;
            return (
              <li
                key={step.id}
                aria-current={step.status === "in_progress" ? "step" : undefined}
                className="flex items-start gap-2 text-xs leading-5"
              >
                <Icon
                  aria-hidden="true"
                  className={cn(
                    "mt-0.5 size-4 shrink-0",
                    step.status === "completed"
                      ? "text-primary"
                      : step.status === "failed"
                        ? "text-destructive"
                        : step.status === "in_progress"
                          ? "animate-spin text-primary motion-reduce:animate-none"
                          : "text-muted-foreground",
                  )}
                />
                <span
                  className={cn(
                    "min-w-0 break-words [overflow-wrap:anywhere]",
                    step.status === "completed" && "text-muted-foreground",
                  )}
                >
                  <span className="sr-only">{statusLabels[step.status]}: </span>
                  {step.description}
                  {(step.status === "failed" || step.status === "skipped") && (
                    <span className="ml-2 text-muted-foreground">{statusLabels[step.status]}</span>
                  )}
                </span>
              </li>
            );
          })}
        </ol>
      </section>
    </aside>
  );
}
