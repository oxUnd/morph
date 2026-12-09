import type { StreamItem } from "./stream-reducer";
import { asRecord, toolFailed, toolOutput } from "./tool-output";
import { type ToolItem, toolPhase } from "./tool-presentation";

export type PlanStepStatus = "pending" | "in_progress" | "completed" | "failed" | "skipped";
export interface PlanStep {
  id: number;
  description: string;
  status: PlanStepStatus;
}
export interface SessionPlan {
  id: string;
  name: string;
  goal: string;
  steps: PlanStep[];
}
export interface PlanState {
  plans: SessionPlan[];
  selectedPlanId?: string;
  explanation?: string;
}

export interface CompletedPlanItem {
  kind: "plan";
  id: string;
  turnId: string;
  plan: SessionPlan;
  explanation?: string;
}

export function planCompleted(plan: SessionPlan): boolean {
  return plan.steps.length > 0 && plan.steps.every((step) => step.status === "completed");
}

export function activePlans(state: PlanState | null): PlanState | null {
  if (!state) return null;
  const plans = state.plans.filter((plan) => !planCompleted(plan));
  return plans.length ? { ...state, plans } : null;
}

export function completedPlanItems(
  previous: PlanState | null,
  current: PlanState | null,
  source: { id: string; turnId: string },
): CompletedPlanItem[] {
  return (current?.plans ?? [])
    .filter((plan) => {
      const before = previous?.plans.find(
        (entry) => entry.id === plan.id || entry.name === plan.name,
      );
      return planCompleted(plan) && (!before || !planCompleted(before));
    })
    .map((plan) => ({
      kind: "plan",
      id: `completed-plan-${source.id}-${plan.id}`,
      turnId: source.turnId,
      plan,
      explanation: plan.id === current?.selectedPlanId ? current.explanation : undefined,
    }));
}

function stepStatus(value: unknown): value is PlanStepStatus {
  return (
    value === "pending" ||
    value === "in_progress" ||
    value === "completed" ||
    value === "failed" ||
    value === "skipped"
  );
}

function readStep(value: unknown): PlanStep | null {
  const step = asRecord(value);
  return typeof step.id === "number" &&
    Number.isInteger(step.id) &&
    step.id > 0 &&
    typeof step.description === "string" &&
    step.description.trim() &&
    stepStatus(step.status)
    ? { id: step.id, description: step.description, status: step.status }
    : null;
}

function readPlan(value: unknown): SessionPlan | null {
  const plan = asRecord(value);
  if (
    typeof plan.id !== "string" ||
    !plan.id ||
    typeof plan.name !== "string" ||
    !Array.isArray(plan.steps)
  )
    return null;
  const steps = plan.steps.map(readStep);
  if (steps.some((step) => !step)) return null;
  const valid = steps.filter((step): step is PlanStep => !!step);
  if (new Set(valid.map((step) => step.id)).size !== valid.length) return null;
  return {
    id: plan.id,
    name: plan.name,
    goal: typeof plan.goal === "string" ? plan.goal : "",
    steps: valid,
  };
}

export function parsePlanState(value: unknown): PlanState | null {
  const envelope = asRecord(value);
  if (toolFailed(envelope)) return null;
  // Live results can also promote a plan_state summary onto the envelope.
  // The nested data owns the complete registry; the summary omits its steps.
  const nested = asRecord(envelope.data);
  const data = nested.kind === "plan_state" ? nested : envelope;
  if (data.kind !== "plan_state" || !Array.isArray(data.plans)) return null;
  const plans = data.plans.map(readPlan);
  if (plans.some((plan) => !plan)) return null;
  const valid = plans.filter((plan): plan is SessionPlan => !!plan);
  if (new Set(valid.map((plan) => plan.id)).size !== valid.length) return null;
  return {
    plans: valid,
    selectedPlanId: typeof data.selected_plan_id === "string" ? data.selected_plan_id : undefined,
    explanation: typeof data.explanation === "string" ? data.explanation : undefined,
  };
}

// Older update_plan results contain only an acknowledgement. Their successful
// request still contains the complete checklist; pending/failed calls do not.
export function planStateAfterResult(
  item: ToolItem,
  items: StreamItem[],
  previous: PlanState | null,
): PlanState | null {
  if (
    (item.tool !== "plan" && item.tool !== "update_plan") ||
    item.status !== "done" ||
    toolPhase(item) !== "result" ||
    toolFailed(item.result)
  )
    return previous;
  const state = parsePlanState(item.result);
  if (state) return state;
  if (
    item.tool !== "update_plan" ||
    !item.toolCallId ||
    toolOutput(item.result).trim() !== "Plan updated"
  )
    return previous;
  const request = items.find(
    (candidate) =>
      candidate.kind === "tool" &&
      toolPhase(candidate) === "call" &&
      candidate.tool === item.tool &&
      candidate.turnId === item.turnId &&
      candidate.toolCallId === item.toolCallId,
  );
  if (request?.kind !== "tool") return previous;
  const args = asRecord(request.args);
  if (!Array.isArray(args.plan) || !args.plan.length) return previous;
  const steps = args.plan.map((value, index) => {
    const step = asRecord(value);
    return readStep({ id: index + 1, description: step.step, status: step.status });
  });
  if (steps.some((step) => !step)) return previous;
  const existing = previous?.plans.find((plan) => plan.name === "Task plan");
  const plan: SessionPlan = {
    id: existing?.id ?? "update_plan",
    name: "Task plan",
    goal: existing?.goal ?? "",
    steps: steps.filter((step): step is PlanStep => !!step),
  };
  return {
    plans: [...(previous?.plans.filter((entry) => entry.id !== plan.id) ?? []), plan],
    selectedPlanId: plan.id,
    explanation: typeof args.explanation === "string" ? args.explanation : undefined,
  };
}

export function plansFromTranscript(items: StreamItem[]): PlanState | null {
  return items.reduce<PlanState | null>(
    (state, item) => (item.kind === "tool" ? planStateAfterResult(item, items, state) : state),
    null,
  );
}
