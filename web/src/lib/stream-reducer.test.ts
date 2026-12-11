import { describe, expect, it } from "vitest";
import { createInitialStreamState, streamReducer } from "@/lib/stream-reducer";
import type { SessionEvent } from "@/types/events";

function dispatchEvent(
  state: ReturnType<typeof createInitialStreamState>,
  event: SessionEvent,
  eventId = event.id,
) {
  return streamReducer(state, { type: "event", eventId, event });
}

describe("streamReducer interactions", () => {
  it("turns ask_user into a pending interaction", () => {
    const state = dispatchEvent(createInitialStreamState(), {
      id: 1,
      type: "ask_user",
      data: {
        turn_id: "turn-1",
        message: "Need input",
        data: {
          request_id: "req-1",
          question: "Proceed?",
          choices: ["yes", "no"],
          selection_mode: "single",
          min_choices: 1,
          max_choices: 1,
          recommended_indices: [0],
          response_policy: "required",
        },
      },
    });

    expect(state.phase).toBe("waiting");
    expect(state.pending[0]).toMatchObject({
      kind: "ask_user",
      id: "req-1",
      turnId: "turn-1",
    });
  });

  it("distinguishes tool and operation approvals", () => {
    const toolState = dispatchEvent(createInitialStreamState(), {
      id: 2,
      type: "approval_required",
      data: {
        turn_id: "turn-1",
        message: "Allow exec?",
        data: { tool: "exec", args: { command: "ls" } },
      },
    });
    expect(toolState.pending[0]).toMatchObject({
      kind: "approval",
      variant: "tool",
      data: { tool: "exec" },
    });

    const operationState = dispatchEvent(toolState, {
      id: 3,
      type: "operation_approval_required",
      data: {
        turn_id: "turn-1",
        message: "Allow git access?",
        data: {
          tool: "exec",
          action: "git push",
          target: "origin/main",
          scope: "session",
          reason: "Push the branch",
          access: "write",
          programs: ["git"],
        },
      },
    });
    expect(operationState.pending[1]).toMatchObject({
      kind: "approval",
      variant: "operation",
      data: { action: "git push" },
    });
  });

  it("removes the interaction when the backend resolves it", () => {
    const waiting = dispatchEvent(createInitialStreamState(), {
      id: 4,
      type: "ask_user",
      data: {
        turn_id: "turn-1",
        message: "Need input",
        data: {
          request_id: "req-1",
          question: "Proceed?",
          choices: ["yes", "no"],
          selection_mode: "single",
          min_choices: 1,
          max_choices: 1,
          recommended_indices: [],
          response_policy: "required",
        },
      },
    });
    const resolved = dispatchEvent(waiting, {
      id: 5,
      type: "interaction.resolved",
      data: { request_id: "req-1" },
    });

    expect(resolved.pending).toEqual([]);
    expect(resolved.phase).toBe("working");
  });
});

describe("streamReducer transcript", () => {
  it("replaces the completed answer preview instead of leaving a duplicate Working block", () => {
    let state = dispatchEvent(createInitialStreamState(), {
      id: 1,
      type: "thought",
      data: { turn_id: "turn", text: "The video " },
    });
    state = dispatchEvent(state, {
      id: 2,
      type: "thought",
      data: { turn_id: "turn", text: "is ready." },
    });
    const previewId = state.items[0]?.id;
    state = dispatchEvent(state, {
      id: 3,
      type: "final",
      data: { turn_id: "turn", text: "The video is ready." },
    });
    expect(state.items).toHaveLength(1);
    expect(state.items[0]).toMatchObject({ kind: "final", text: "The video is ready." });
    expect(state.items[0]?.id).toBe(previewId);
    expect(state.items[0]?.eventKey).toBe("sse:3");
    const replayed = dispatchEvent(state, {
      id: 3,
      type: "final",
      data: { turn_id: "turn", text: "The video is ready." },
    });
    expect(replayed.items).toEqual(state.items);
  });

  it("retains genuine reasoning when the final response arrives", () => {
    const state = dispatchEvent(createInitialStreamState(), {
      id: 1,
      type: "reasoning",
      data: { turn_id: "turn", text: "Answer" },
    });
    const finished = dispatchEvent(state, {
      id: 2,
      type: "final",
      data: { turn_id: "turn", text: "Answer" },
    });
    expect(finished.items).toHaveLength(2);
    expect(finished.items[0]).toMatchObject({ kind: "reasoning", text: "Answer", open: false });
  });

  it("reconciles a normalized final reply in the same streamed answer row", () => {
    const state = dispatchEvent(createInitialStreamState(), {
      id: 1,
      type: "thought",
      data: { turn_id: "turn", text: "![Result](/temporary/image.png)" },
    });
    const finished = dispatchEvent(state, {
      id: 2,
      type: "final",
      data: { turn_id: "turn", text: "![Result](morph-file://output/image.png)" },
    });
    expect(finished.items).toHaveLength(1);
    expect(finished.items[0]).toMatchObject({
      id: state.items[0]?.id,
      kind: "final",
      text: "![Result](morph-file://output/image.png)",
    });
  });

  it("merges reasoning deltas and closes them when a tool starts", () => {
    const first = dispatchEvent(createInitialStreamState(), {
      id: 1,
      type: "reasoning",
      data: { turn_id: "turn-1", text: "Looking " },
    });
    const second = dispatchEvent(first, {
      id: 2,
      type: "thought",
      data: { turn_id: "turn-1", text: "at files" },
    });
    const withTool = dispatchEvent(second, {
      id: 3,
      type: "tool_call",
      data: { turn_id: "turn-1", tool: "file_read", args: { path: "a.c" } },
    });

    expect(withTool.items[0]).toMatchObject({
      kind: "reasoning",
      text: "Looking ",
      source: "reasoning",
      open: false,
    });
    expect(withTool.items[1]).toMatchObject({
      kind: "reasoning",
      text: "at files",
      source: "thought",
      open: false,
    });
    expect(withTool.items[2]).toMatchObject({ kind: "tool", phase: "call", tool: "file_read" });
  });
});

describe("runtime snapshots", () => {
  it("restores backend message attachments without appending the session file inventory", () => {
    const artifact = {
      id: "image",
      turn_id: "old",
      kind: "image",
      mime: "image/png",
      filename: "image.png",
      size_bytes: 5,
      url: "/api/artifacts/image",
    };
    let restored = dispatchEvent(createInitialStreamState(), {
      id: 0,
      type: "snapshot",
      data: {
        turn_id: "latest",
        status: "completed",
        history: {
          items: [
            {
              sequence_no: 2,
              role: "tool",
              tool_call_id: "call",
              turn_id: "old",
              content: "{}",
              artifacts: [artifact],
            },
            { sequence_no: 3, role: "assistant", turn_id: "old", content: "Old answer" },
            { sequence_no: 4, role: "user", turn_id: "latest", content: "Next question" },
          ],
        },
        artifacts: {
          items: Array.from({ length: 5 }, (_, index) => ({ ...artifact, id: `old-${index}` })),
        },
      },
    });
    expect(restored.items.map((item) => item.kind)).toEqual(["tool", "artifact", "final", "user"]);
    restored = dispatchEvent(restored, { id: 20, type: "artifact_ready", data: artifact });
    const replayed = dispatchEvent(restored, { id: 20, type: "artifact_ready", data: artifact });
    expect(replayed.items).toEqual(restored.items);
    expect(restored.items.filter((item) => item.kind === "artifact")).toHaveLength(2);
    expect(restored.items[1]).toMatchObject({ kind: "artifact", id: "image" });
  });

  it("restores a live preview and the exact pending approval id", () => {
    const restored = streamReducer(createInitialStreamState(), {
      type: "event",
      eventId: 80,
      event: {
        id: 80,
        type: "snapshot",
        data: {
          turn_id: "live",
          status: "running",
          stream_text: "partial",
          history: { items: [{ role: "user", turn_id: "live", content: "inspect" }] },
          pending_interactions: [
            {
              interaction_id: "approval-exact",
              kind: "operation_approval",
              request: { tool_name: "apply_patch", action: "write", target: "/tmp/file" },
            },
          ],
        },
      },
    });
    expect(restored.turnId).toBe("live");
    expect(restored.pending[0]?.id).toBe("approval-exact");
    expect(restored.phase).toBe("waiting");
    expect(
      restored.items.some((item) => item.kind === "reasoning" && item.text === "partial"),
    ).toBe(true);
  });

  it("restores a completed answer without marking the turn active", () => {
    const restored = streamReducer(createInitialStreamState(), {
      type: "event",
      eventId: 90,
      event: {
        id: 90,
        type: "snapshot",
        data: {
          turn_id: "done",
          status: "completed",
          final_text: "persisted answer",
          pending_interactions: [],
        },
      },
    });
    expect(restored.turnId).toBeNull();
    expect(restored.phase).toBe("idle");
    expect(restored.items).toContainEqual(
      expect.objectContaining({ kind: "final", text: "persisted answer" }),
    );
  });
});

it("keeps repeated calls to the same tool separate and preserves tool failures", () => {
  let state = createInitialStreamState();
  for (const id of ["first", "second"]) {
    state = dispatchEvent(state, {
      id: 0,
      type: "tool_call",
      data: { turn_id: "turn", tool: "exec", tool_call_id: id, args: {} },
    });
  }
  state = dispatchEvent(state, {
    id: 0,
    type: "tool_result",
    data: {
      turn_id: "turn",
      tool: "exec",
      tool_call_id: "first",
      result: { ok: false, error: "denied" },
    },
  });
  expect(state.items).toHaveLength(3);
  expect(state.items[0]).toMatchObject({ toolCallId: "first", phase: "call", status: "running" });
  expect(state.items[1]).toMatchObject({ toolCallId: "second", phase: "call", status: "running" });
  expect(state.items[2]).toMatchObject({ toolCallId: "first", phase: "result", status: "error" });
});

it("preserves repeated queued feedback across a reconnect until consumption is confirmed", () => {
  let state = dispatchEvent(createInitialStreamState(), {
    id: 0,
    type: "turn_start",
    data: { turn_id: "turn" },
  });
  state = streamReducer(state, { type: "user", id: "initial", text: "Same text", turnId: "turn" });
  state = streamReducer(state, {
    type: "accepted",
    id: "initial",
    turnId: "turn",
    feedback: false,
  });
  state = streamReducer(state, { type: "user", id: "feedback", text: "Same text", turnId: "turn" });
  state = streamReducer(state, {
    type: "accepted",
    id: "feedback",
    turnId: "turn",
    feedback: true,
  });
  state = dispatchEvent(state, {
    id: 0,
    type: "snapshot",
    data: {
      turn_id: "turn",
      status: "running",
      history: { items: [{ role: "user", turn_id: "turn", content: "Same text" }] },
    },
  });
  expect(state.items.filter((item) => item.kind === "user")).toHaveLength(2);
  expect(state.items.find((item) => item.id === "feedback")).toMatchObject({ delivery: "queued" });
  state = dispatchEvent(state, {
    id: 0,
    type: "runtime_event",
    data: { turn_id: "turn", event: { name: "react.user.steer", data: { text: "Same text" } } },
  });
  expect(
    state.items.filter((item) => item.kind === "user" && item.delivery === "delivered"),
  ).toHaveLength(2);
});

it("places feedback at its consumption event after work that continued while it was queued", () => {
  let state = dispatchEvent(createInitialStreamState(), {
    id: 0,
    type: "turn_start",
    data: { turn_id: "turn" },
  });
  state = streamReducer(state, {
    type: "user",
    id: "feedback",
    text: "Revised input",
    turnId: "turn",
  });
  state = streamReducer(state, {
    type: "accepted",
    id: "feedback",
    turnId: "turn",
    feedback: true,
  });
  state = dispatchEvent(state, {
    id: 1,
    type: "reasoning",
    data: { turn_id: "turn", text: "Earlier reasoning" },
  });
  state = dispatchEvent(state, {
    id: 2,
    type: "tool_call",
    data: { turn_id: "turn", tool: "img_gen", tool_call_id: "before", args: {} },
  });
  state = dispatchEvent(state, {
    id: 3,
    type: "runtime_event",
    data: { turn_id: "turn", event: { name: "react.user.steer", data: { text: "Revised input" } } },
  });
  state = dispatchEvent(state, {
    id: 4,
    type: "reasoning",
    data: { turn_id: "turn", text: "Revised reasoning" },
  });
  expect(state.items.map((item) => item.kind)).toEqual(["reasoning", "tool", "user", "reasoning"]);
  expect(state.items[2]).toMatchObject({ id: "feedback", delivery: "delivered" });
  expect(state.items[0]).toMatchObject({ text: "Earlier reasoning", open: false });
  expect(state.items[3]).toMatchObject({ text: "Revised reasoning", open: true });
});

it("scopes provider tool call ids to their turn", () => {
  let state = dispatchEvent(createInitialStreamState(), {
    id: 0,
    type: "tool_call",
    data: { turn_id: "old", tool: "exec", tool_call_id: "reused", args: { command: "old" } },
  });
  state = dispatchEvent(state, {
    id: 0,
    type: "tool_call",
    data: { turn_id: "new", tool: "exec", tool_call_id: "reused", args: { command: "new" } },
  });
  expect(state.items).toHaveLength(2);
  expect(state.items[0]).toMatchObject({ turnId: "old", args: { command: "old" } });
  expect(state.items[1]).toMatchObject({ turnId: "new", args: { command: "new" } });
});

describe("strict server chronology", () => {
  it("does not join text deltas across a consumed user message or a different source", () => {
    let state = createInitialStreamState();
    const events: SessionEvent[] = [
      { id: 1, type: "reasoning", data: { turn_id: "A", text: "Before" } },
      {
        id: 2,
        type: "runtime_event",
        data: { turn_id: "A", event: { name: "react.user.steer", data: { text: "Correction" } } },
      },
      { id: 3, type: "reasoning", data: { turn_id: "A", text: "After" } },
      { id: 4, type: "thought", data: { turn_id: "A", text: "Public update" } },
      { id: 5, type: "reasoning", data: { turn_id: "B", text: "Other turn" } },
      { id: 6, type: "reasoning", data: { turn_id: "A", text: "A resumes" } },
    ];
    for (const event of events) state = dispatchEvent(state, event);
    expect(state.items.map((item) => "text" in item && item.text)).toEqual([
      "Before",
      "Correction",
      "After",
      "Public update",
      "Other turn",
      "A resumes",
    ]);
  });

  it("keeps parallel calls and reversed completion order as four separate events", () => {
    let state = createInitialStreamState();
    for (const [id, type, call] of [
      [1, "tool_call", "A"],
      [2, "tool_call", "B"],
      [3, "tool_result", "B"],
      [4, "tool_result", "A"],
    ] as const) {
      state = dispatchEvent(state, {
        id,
        type,
        data: { turn_id: "turn", tool: "exec", tool_call_id: call, args: {}, result: call },
      });
    }
    expect(
      state.items.map((item) => item.kind === "tool" && [item.phase, item.toolCallId]),
    ).toEqual([
      ["call", "A"],
      ["call", "B"],
      ["result", "B"],
      ["result", "A"],
    ]);
    expect(state.items[0]).not.toHaveProperty("result");
  });

  it("does not pull later streamed output backwards across another server event", () => {
    let state = createInitialStreamState();
    const events: SessionEvent[] = [
      {
        id: 1,
        type: "tool_call",
        data: { turn_id: "turn", tool: "exec", tool_call_id: "call", args: {} },
      },
      {
        id: 2,
        type: "tool_stream",
        data: {
          turn_id: "turn",
          tool: "exec",
          tool_call_id: "call",
          kind: "stdout",
          text: "first",
        },
      },
      { id: 3, type: "reflection", data: { turn_id: "turn", text: "boundary" } },
      {
        id: 4,
        type: "tool_stream",
        data: {
          turn_id: "turn",
          tool: "exec",
          tool_call_id: "call",
          kind: "stdout",
          text: "second",
        },
      },
      {
        id: 5,
        type: "tool_result",
        data: { turn_id: "turn", tool: "exec", tool_call_id: "call", result: "done" },
      },
    ];
    for (const event of events) state = dispatchEvent(state, event);
    expect(state.items.map((item) => (item.kind === "tool" ? item.phase : item.kind))).toEqual([
      "call",
      "stream",
      "reflection",
      "stream",
      "result",
    ]);
    expect(state.items[1]).toMatchObject({ stream: "first" });
    expect(state.items[3]).toMatchObject({ stream: "second" });
  });

  it("deduplicates a replayed runtime event but retains another event with identical text", () => {
    let state = createInitialStreamState();
    state = dispatchEvent(state, {
      id: 1,
      type: "final",
      data: { turn_id: "turn", text: "Same", sequence: 10 },
    });
    state = dispatchEvent(state, {
      id: 2,
      type: "final",
      data: { turn_id: "turn", text: "Same", sequence: 10 },
    });
    state = dispatchEvent(state, {
      id: 3,
      type: "final",
      data: { turn_id: "turn", text: "Same", sequence: 11 },
    });
    expect(state.items).toHaveLength(2);
    expect(state.items.map((item) => item.eventKey)).toEqual([
      "runtime:10:final",
      "runtime:11:final",
    ]);
  });

  it("deduplicates repeated delta events even after they extended an existing row", () => {
    let state = createInitialStreamState();
    for (const [id, sequence, text] of [
      [1, 10, "first"],
      [2, 11, " second"],
      [3, 11, " second"],
    ] as const) {
      state = dispatchEvent(state, {
        id,
        type: "reasoning",
        data: { turn_id: "turn", text, sequence },
      });
    }
    expect(state.items).toHaveLength(1);
    expect(state.items[0]).toMatchObject({ text: "first second" });
  });

  it("restores snapshot events in their given interleaved order, including consumed input", () => {
    const state = dispatchEvent(createInitialStreamState(), {
      id: 30,
      type: "snapshot",
      data: {
        turn_id: "A",
        status: "running",
        sequence: 20,
        events: [
          {
            name: "tool.call",
            turn_id: "A",
            sequence: 1,
            data: { tool: "exec", tool_call_id: "call", args: {} },
          },
          { name: "react.user.steer", turn_id: "A", sequence: 2, data: { text: "Correction" } },
          { name: "react.final", turn_id: "B", sequence: 3, data: { text: "B finished" } },
          {
            name: "tool.result",
            turn_id: "A",
            sequence: 4,
            data: { tool: "exec", tool_call_id: "call", result: "A result" },
          },
          {
            name: "react.reasoning.delta",
            turn_id: "A",
            sequence: 5,
            data: { text: "A continues" },
          },
        ],
      },
    });
    expect(state.items.map((item) => (item.kind === "tool" ? item.phase : item.kind))).toEqual([
      "call",
      "user",
      "final",
      "result",
      "reasoning",
    ]);
    expect(state.items.map((item) => item.eventKey)).toEqual([
      "runtime:1:tool_call",
      "runtime:2:runtime_event",
      "runtime:3:final",
      "runtime:4:tool_result",
      "runtime:5:reasoning",
    ]);
  });
});

it("does not mutate a prior closed text row while attaching its call identity", () => {
  const state = createInitialStreamState();
  state.items = [
    {
      kind: "reasoning",
      id: "closed",
      turnId: "turn",
      source: "reasoning",
      text: "Analysis",
      open: false,
    },
  ];
  Object.freeze(state.items[0]);
  Object.freeze(state.items);
  const next = dispatchEvent(state, {
    id: 1,
    type: "tool_call",
    data: { turn_id: "turn", tool: "exec", tool_call_id: "call", args: {} },
  });
  expect(state.items[0]).not.toHaveProperty("callAnchor");
  expect(next.items[0]).toMatchObject({ id: "closed", callAnchor: "call" });
});
