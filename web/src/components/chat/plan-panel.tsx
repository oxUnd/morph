import { Check, ChevronDown, Circle, ListTodo, Loader2, Minus, TriangleAlert } from "lucide-react";
import { useId, useState } from "react";
import type { PlanState, PlanStepStatus } from "@/lib/plan-state";
import { cn } from "@/lib/utils";

const statusLabels: Record<PlanStepStatus, string> = {
  pending: "Pending",
  in_progress: "In progress",
  completed: "Completed",
  failed: "Failed",
  skipped: "Skipped",
};

export function PlanPanel({
  state,
  defaultOpen = true,
  collapsed = false,
  presentation = "floating",
  onInspect,
}: {
  state: PlanState | null;
  defaultOpen?: boolean;
  collapsed?: boolean;
  presentation?: "floating" | "feed";
  onInspect?: () => void;
}) {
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
  const inFeed = presentation === "feed";
  const completed = plan.steps.filter((step) => step.status === "completed").length;
  const current = plan.steps.find((step) => step.status === "in_progress");
  const explanation = (plan.id === state?.selectedPlanId ? state?.explanation : "") || plan.goal;
  return (
    <aside
      aria-label={inFeed ? "Completed plan" : "Session plan"}
      className={cn(
        inFeed
          ? "min-w-0 py-1"
          : "pointer-events-auto max-w-sm overflow-hidden rounded-xl bg-card shadow-md",
        !inFeed && (open ? "w-full" : "w-auto"),
      )}
    >
      <button
        type="button"
        aria-label={`Plan: ${completed} of ${plan.steps.length} tasks completed`}
        aria-expanded={open}
        aria-controls={id}
        className={cn(
          "flex w-full items-center gap-2 text-left text-xs outline-none hover:bg-muted/50 focus-visible:ring-2 focus-visible:ring-inset focus-visible:ring-ring",
          inFeed ? "rounded py-1" : "rounded-xl px-3 py-2.5",
        )}
        onClick={() => {
          if (!open) onInspect?.();
          setExpanded(!open);
        }}
      >
        {inFeed ? (
          <Check className="size-4 shrink-0 text-primary" />
        ) : (
          <ListTodo className="size-4 shrink-0 text-primary" />
        )}
        <span className="flex-1 font-medium">{inFeed ? "Plan completed" : "Plan"}</span>
        <span className="tabular-nums text-muted-foreground">
          {completed}/{plan.steps.length}
        </span>
        <ChevronDown className={cn("size-3.5 text-muted-foreground", !open && "-rotate-90")} />
      </button>
      <p role="status" className="sr-only">
        {completed} of {plan.steps.length} tasks completed.
        {current ? ` In progress: ${current.description}` : ""}
      </p>
      <section
        id={id}
        hidden={!open}
        aria-label="Plan details"
        // biome-ignore lint/a11y/noNoninteractiveTabindex: the bounded plan reader needs keyboard scrolling
        tabIndex={0}
        className="max-h-[min(28dvh,15rem)] overflow-y-auto overscroll-contain pt-1 outline-none focus-visible:ring-2 focus-visible:ring-inset focus-visible:ring-ring"
      >
        {plans.length > 1 && (
          <div className={cn("pb-2", !inFeed && "px-3")}>
            <select
              aria-label="Choose plan"
              value={plan.id}
              onChange={(event) => setSelection(event.target.value)}
              className="w-full rounded border border-input bg-background p-1.5 text-xs focus-visible:outline-2 focus-visible:outline-ring"
            >
              {plans.map((entry) => (
                <option key={entry.id} value={entry.id}>
                  {entry.name}
                </option>
              ))}
            </select>
          </div>
        )}
        {explanation && (
          <p className={cn("break-words pb-2 text-xs text-muted-foreground", !inFeed && "px-3")}>
            {explanation}
          </p>
        )}
        <ol aria-label="Plan tasks" className={cn("space-y-2 pb-3", !inFeed && "px-3")}>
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
