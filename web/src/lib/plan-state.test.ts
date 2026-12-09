import { describe, expect, it } from "vitest";
import {
  activePlans,
  type PlanStepStatus,
  parsePlanState,
  plansFromTranscript,
} from "./plan-state";
import {
  createInitialStreamState,
  type StreamItem,
  type StreamState,
  streamReducer,
} from "./stream-reducer";
import { historyItems, mergeTranscript } from "./transcript";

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

function update(state: StreamState, value: unknown): StreamState {
  const id = state.lastEventId + 1;
  return streamReducer(state, {
    type: "event",
    eventId: id,
    event: {
      id,
      type: "runtime_event",
      data: { turn_id: "turn", event: { name: "plan.updated", data: value } },
    },
  });
}

function completedHistory() {
  const metadata = { turn_id: "turn", token_count: 0, compressed: 0, created_at: 0 };
  return [
    {
      ...metadata,
      id: 1,
      role: "assistant" as const,
      kind: "assistant_tool_calls",
      content: "",
      payload_json: JSON.stringify({
        calls: [
          {
            tool_call_id: "complete",
            name: "update_plan",
            arguments: {
              plan: registry(["completed", "completed", "completed"]).plans[0]?.steps.map(
                (step) => ({ step: step.description, status: step.status }),
              ),
            },
          },
        ],
      }),
    },
    {
      ...metadata,
      id: 2,
      role: "tool" as const,
      tool_name: "update_plan",
      tool_call_id: "complete",
      content: JSON.stringify(result.result),
    },
    { ...metadata, id: 3, role: "assistant" as const, content: "Delivered" },
  ];
}

describe("completed plans in the feed", () => {
  it("archives only fully completed nonempty plans, leaving unfinished plans floating", () => {
    for (const statuses of [
      [],
      ["pending"],
      ["in_progress"],
      ["failed"],
      ["skipped"],
    ] as PlanStepStatus[][]) {
      const state = update(createInitialStreamState(), registry(statuses));
      expect(state.items).toEqual([]);
      expect(activePlans(state.plan)?.plans).toHaveLength(1);
    }
    const value = registry(["completed", "completed", "completed"]);
    value.plans.push(
      ...registry().plans.map((plan) => ({ ...plan, id: "active", name: "Follow-up" })),
    );
    const state = update(createInitialStreamState(), value);
    expect(state.items.map((item) => item.kind)).toEqual(["plan"]);
    expect(activePlans(state.plan)?.plans.map((plan) => plan.id)).toEqual(["active"]);
  });

  it("keeps one completion at its delivery boundary across repeated events and tool acknowledgements", () => {
    const initial = update(createInitialStreamState(), registry());
    const finished = registry(["completed", "completed", "completed"]);
    let state = update(initial, finished);
    const receipt = state.items[0];
    state = update(state, finished);
    state = streamReducer(state, {
      type: "event",
      eventId: state.lastEventId + 1,
      event: {
        id: state.lastEventId + 1,
        type: "tool_result",
        data: {
          turn_id: "turn",
          tool: "plan",
          tool_call_id: "complete",
          result: { ok: true, data: finished },
        },
      },
    });
    state = streamReducer(state, { type: "user", id: "later", turnId: "turn", text: "Next task" });
    expect(state.items.filter((item) => item.kind === "plan")).toEqual([receipt]);
    expect(state.items.at(-1)?.kind).toBe("user");
    expect(activePlans(state.plan)).toBeNull();
  });

  it("shows reopened work again and records a later completion without changing the old receipt", () => {
    let state = update(
      createInitialStreamState(),
      registry(["completed", "completed", "completed"]),
    );
    const receipt = state.items[0];
    state = update(state, registry());
    expect(activePlans(state.plan)?.plans).toHaveLength(1);
    expect(state.items[0]).toBe(receipt);
    state = update(state, registry(["completed", "completed", "completed"]));
    expect(state.items.filter((item) => item.kind === "plan")).toHaveLength(2);
    expect(state.items[0]).toBe(receipt);
    expect(state.items[1]?.id).not.toBe(receipt?.id);
  });

  it("restores completion from successful update_plan history and reconciles native event identities", () => {
    const history = completedHistory();
    const stored = historyItems(history);
    expect(stored.map((item) => item.kind)).toEqual(["tool", "tool", "plan", "final"]);
    const live = update(
      createInitialStreamState(),
      registry(["completed", "completed", "completed"]),
    );
    const merged = mergeTranscript(history, live.items);
    expect(merged.filter((item) => item.kind === "plan")).toHaveLength(1);
    expect(merged.map((item) => item.kind)).toEqual(["tool", "tool", "plan", "final"]);
    const restored = streamReducer(live, {
      type: "event",
      eventId: 2,
      event: {
        id: 2,
        type: "snapshot",
        data: {
          turn_id: "turn",
          status: "completed",
          history: { items: history },
          events: [
            {
              name: "plan.updated",
              turn_id: "turn",
              data: registry(["completed", "completed", "completed"]),
            },
          ],
        },
      },
    });
    expect(restored.items.filter((item) => item.kind === "plan")).toHaveLength(1);
    expect(activePlans(restored.plan)).toBeNull();
  });

  it("retains confirmed completion before a surviving later answer during partial recovery", () => {
    let state = update(
      createInitialStreamState(),
      registry(["completed", "completed", "completed"]),
    );
    const id = state.lastEventId + 1;
    state = streamReducer(state, {
      type: "event",
      eventId: id,
      event: { id, type: "final", data: { turn_id: "turn", text: "Delivered" } },
    });
    const history = completedHistory().slice(-1);
    state = streamReducer(state, {
      type: "event",
      eventId: 3,
      event: {
        id: 3,
        type: "snapshot",
        data: { turn_id: "turn", status: "completed", history: { items: history }, events: [] },
      },
    });
    expect(state.items.map((item) => item.kind)).toEqual(["plan", "final"]);
    expect(activePlans(state.plan)).toBeNull();
    expect(streamReducer(state, { type: "reset" }).items).toEqual([]);
  });
});

describe("session plan state", () => {
  it("reads the complete native result data before its promoted outer summary", () => {
    const data = registry();
    const result = {
      ok: true,
      data,
      ui: { component: "plan", version: "1", summary: { kind: "plan_state", count: 1 } },
      kind: "plan_state",
      command: "create",
      count: 1,
      selected_plan_id: data.selected_plan_id,
    };
    expect(parsePlanState(JSON.stringify(result))).toEqual(parsePlanState(data));
    expect(parsePlanState({ ...result, ok: false })).toBeNull();
  });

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
