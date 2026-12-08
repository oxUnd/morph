import { describe, expect, it } from "vitest";
import { type PlanStepStatus, parsePlanState, plansFromTranscript } from "./plan-state";
import { createInitialStreamState, type StreamItem, streamReducer } from "./stream-reducer";
import { historyItems } from "./transcript";

function registry(statuses: PlanStepStatus[] = ["completed", "in_progress", "pending"]) {
  return {
    kind: "plan_state",
    selected_plan_id: "pln_demo",
    plans: [
      {
        id: "pln_demo",
        name: "Task plan",
        goal: "Build and validate the workspace",
        steps: statuses.map((status, index) => ({
          id: index + 1,
          description: ["Inspect", "Implement", "Verify"][index],
          status,
        })),
      },
    ],
  };
}
const request: Extract<StreamItem, { kind: "tool" }> = {
  kind: "tool",
  phase: "call",
  id: "request",
  turnId: "turn",
  tool: "update_plan",
  toolCallId: "plan-call",
  args: {
    explanation: "Begin implementation",
    plan: [
      { step: "Inspect", status: "completed" },
      { step: "Implement", status: "in_progress" },
    ],
  },
  status: "running",
};
const result: Extract<StreamItem, { kind: "tool" }> = {
  ...request,
  phase: "result",
  id: "result",
  args: {},
  status: "done",
  result: { ok: true, data: { text: "Plan updated" } },
};

describe("session plan state", () => {
  it("reads the core registry and structured tool envelope without inventing statuses", () => {
    expect(parsePlanState(registry())?.plans[0]?.steps.map((step) => step.status)).toEqual([
      "completed",
      "in_progress",
      "pending",
    ]);
    expect(parsePlanState(JSON.stringify({ ok: true, data: registry() }))).toEqual(
      parsePlanState(registry()),
    );
    expect(parsePlanState({ ...registry(), plans: [] })).toMatchObject({ plans: [] });
    expect(parsePlanState({ ok: false, data: registry() })).toBeNull();
    expect(
      parsePlanState({
        kind: "plan_state",
        plans: [
          { ...registry().plans[0], steps: [{ id: 1, description: "Work", status: "unknown" }] },
        ],
      }),
    ).toBeNull();
    expect(
      parsePlanState({ kind: "plan_state", plans: [...registry().plans, ...registry().plans] }),
    ).toBeNull();
  });

  it("only restores acknowledged update_plan requests with matching call and turn identity", () => {
    expect(plansFromTranscript([request])).toBeNull();
    expect(plansFromTranscript([request, { ...result, status: "error" }])).toBeNull();
    expect(
      plansFromTranscript([request, { ...result, result: "tool error: update_plan timed out" }]),
    ).toBeNull();
    expect(plansFromTranscript([request, { ...result, turnId: "other" }])).toBeNull();
    expect(plansFromTranscript([request, { ...result, toolCallId: "other" }])).toBeNull();
    expect(plansFromTranscript([request, result])).toMatchObject({
      explanation: "Begin implementation",
      plans: [
        {
          name: "Task plan",
          steps: [
            { description: "Inspect", status: "completed" },
            { description: "Implement", status: "in_progress" },
          ],
        },
      ],
    });
  });

  it("restores plan tool results and later checklist updates from persisted history", () => {
    const items = historyItems([
      {
        id: 1,
        role: "tool",
        tool_name: "plan",
        tool_call_id: "create",
        turn_id: "turn",
        content: JSON.stringify({ ok: true, data: registry() }),
        token_count: 0,
        compressed: 0,
        created_at: 0,
      },
      {
        id: 2,
        role: "assistant",
        kind: "assistant_tool_calls",
        turn_id: "turn",
        content: "",
        payload_json: JSON.stringify({
          calls: [{ tool_call_id: "plan-call", name: "update_plan", arguments: request.args }],
        }),
        token_count: 0,
        compressed: 0,
        created_at: 0,
      },
      {
        id: 3,
        role: "tool",
        tool_name: "update_plan",
        tool_call_id: "plan-call",
        turn_id: "turn",
        content: JSON.stringify(result.result),
        token_count: 0,
        compressed: 0,
        created_at: 0,
      },
    ]);
    expect(plansFromTranscript(items)).toMatchObject({
      selectedPlanId: "pln_demo",
      plans: [{ id: "pln_demo", steps: [{ status: "completed" }, { status: "in_progress" }] }],
    });
  });

  it("consumes live plan.updated without adding feed rows and ignores child plans and failed changes", () => {
    let state = streamReducer(createInitialStreamState(), {
      type: "event",
      eventId: 1,
      event: {
        id: 1,
        type: "runtime_event",
        data: {
          turn_id: "turn",
          agent_id: "/root",
          event: { name: "plan.updated", data: registry() },
        },
      },
    });
    expect(state.items).toEqual([]);
    expect(state.plan).toEqual(parsePlanState(registry()));
    const plan = state.plan;
    state = streamReducer(state, {
      type: "event",
      eventId: 2,
      event: {
        id: 2,
        type: "runtime_event",
        data: {
          turn_id: "turn",
          agent_id: "/root/child",
          event: { name: "plan.updated", data: registry(["completed", "completed", "completed"]) },
        },
      },
    });
    expect(state.plan).toBe(plan);
    state = streamReducer(state, {
      type: "event",
      eventId: 3,
      event: { id: 3, type: "turn_end", data: { turn_id: "turn", status: "completed" } },
    });
    expect(state.plan).toBe(plan);
    expect(state.plan?.plans[0]?.steps[1]?.status).toBe("in_progress");
  });

  it("restores plan events, preserves partial reconnect state and honors explicit clearing and reset", () => {
    const restored = streamReducer(createInitialStreamState(), {
      type: "event",
      eventId: 1,
      event: {
        id: 1,
        type: "snapshot",
        data: {
          turn_id: "turn",
          status: "running",
          events: [{ name: "plan.updated", turn_id: "turn", agent_id: "/root", data: registry() }],
        },
      },
    });
    expect(restored.plan).toEqual(parsePlanState(registry()));
    const partial = streamReducer(restored, {
      type: "event",
      eventId: 2,
      event: {
        id: 2,
        type: "snapshot",
        data: { turn_id: "turn", status: "running", events: [], history: { items: [] } },
      },
    });
    expect(partial.plan).toBe(restored.plan);
    const cleared = streamReducer(restored, {
      type: "event",
      eventId: 2,
      event: {
        id: 2,
        type: "runtime_event",
        data: {
          turn_id: "turn",
          event: { name: "plan.updated", data: { kind: "plan_state", plans: [] } },
        },
      },
    });
    expect(cleared.plan?.plans).toEqual([]);
    const emptyReplay = streamReducer(cleared, {
      type: "event",
      eventId: 3,
      event: {
        id: 3,
        type: "snapshot",
        data: { turn_id: "turn", status: "running", events: [], history: { items: [] } },
      },
    });
    expect(emptyReplay.plan?.plans).toEqual([]);
    expect(streamReducer(cleared, { type: "reset" }).plan).toBeNull();
  });
});
