import { describe, expect, it } from "vitest";
import { type ProcessGroup, processDuration, processRows } from "./process-presentation";
import { createInitialStreamState, type StreamItem, streamReducer } from "./stream-reducer";
import { historyItems, mergeTranscript } from "./transcript";

const call: StreamItem = {
  kind: "tool",
  phase: "call",
  id: "call",
  turnId: "turn",
  tool: "exec",
  toolCallId: "first",
  args: {},
  status: "running",
  startedAt: 2000,
  endedAt: 2000,
};
const result: StreamItem = {
  ...call,
  phase: "result",
  id: "result",
  result: "Done",
  status: "done",
  startedAt: 6000,
  endedAt: 6000,
};

describe("execution process presentation", () => {
  it("reserves the active process before records arrive and keeps its identity as plan work starts", () => {
    const user: StreamItem = {
      kind: "user",
      id: "prompt",
      turnId: "turn",
      text: "Make a plan",
      startedAt: 1000,
    };
    const initial = processRows([user], "turn");
    const process = initial[1] as ProcessGroup;
    expect(process.rows).toEqual([]);
    expect(process.startedAt).toBe(1000);
    const planned = processRows([user, { ...call, tool: "plan" }], "turn")[1] as ProcessGroup;
    expect(planned.id).toBe(process.id);
    expect(planned.startedAt).toBe(process.startedAt);
    expect(processRows([user])).toEqual([user]);
    expect(processRows([], "turn")).toMatchObject([{ kind: "process", turnId: "turn" }]);
  });

  it("measures elapsed wall time across parallel calls instead of adding their durations", () => {
    const input: StreamItem[] = [
      { kind: "user", id: "user", turnId: "turn", text: "Work", startedAt: 1000 },
      call,
      { ...call, id: "other", toolCallId: "second", startedAt: 3000 },
      { ...result, id: "other-result", toolCallId: "second", startedAt: 5000, endedAt: 5000 },
      result,
      { kind: "final", id: "final", turnId: "turn", text: "Finished", startedAt: 7000 },
    ];
    const original = structuredClone(input);
    const rows = processRows(input);
    expect(rows).toHaveLength(3);
    const group = rows[1] as ProcessGroup;
    expect(group.rows).toHaveLength(2);
    expect(group.rows).toMatchObject([{ toolCallId: "first" }, { toolCallId: "second" }]);
    expect(processDuration(group)).toBe(6);
    expect(group.closed).toBe(true);
    expect(input).toEqual(original);
  });

  it("keeps input, interactions, answers, errors and different turns at their original boundaries", () => {
    const question: StreamItem = {
      kind: "interaction",
      id: "question",
      turnId: "turn",
      label: "Approve?",
    };
    const input: StreamItem = { kind: "user", id: "steer", turnId: "turn", text: "Correction" };
    const answer: StreamItem = { kind: "final", id: "answer", turnId: "turn", text: "Answer" };
    const rows = processRows([
      call,
      question,
      { ...call, id: "next", toolCallId: "next" },
      input,
      result,
      answer,
    ]);
    expect(rows.map((row) => row.kind)).toEqual([
      "process",
      "interaction",
      "process",
      "user",
      "final",
    ]);
    expect((rows[0] as ProcessGroup).rows).toMatchObject([{ events: [call, result] }]);
    expect(rows[1]).toBe(question);
    expect(rows[3]).toBe(input);
    const turns = processRows([
      call,
      { ...call, turnId: "other", id: "other-turn" },
      { ...call, id: "third", toolCallId: "third" },
    ]);
    expect(new Set(turns.map((row) => row.id)).size).toBe(3);
  });

  it("keeps a process identity when partial replay fills earlier reasoning or a request", () => {
    const reasoning: StreamItem = {
      kind: "reasoning",
      source: "thought",
      callAnchor: "first",
      open: false,
      id: "reasoning",
      turnId: "turn",
      text: "Working",
    };
    expect(processRows([result])[0]?.id).toBe(processRows([reasoning, call, result])[0]?.id);
    const group = processRows([result])[0] as ProcessGroup;
    expect(processDuration(group)).toBe(0);
    expect(processDuration({ ...group, startedAt: undefined })).toBeUndefined();
  });

  it("restores recorded timestamps rather than counting snapshot replay as new work", () => {
    const message = {
      id: 1,
      sequence_no: 1,
      turn_id: "turn",
      role: "tool",
      kind: "tool_result",
      tool_name: "exec",
      tool_call_id: "first",
      content: '"Done"',
      token_count: 0,
      compressed: 0,
      created_at: 100,
    };
    const stored = historyItems([message]);
    expect(stored[0]).toMatchObject({ startedAt: 100000, endedAt: 100000 });
    const recovered = mergeTranscript(
      [message],
      [{ ...result, startedAt: undefined, endedAt: undefined }],
    );
    expect(recovered[0]).toMatchObject({ startedAt: 100000, endedAt: 100000 });
    const replayed = mergeTranscript(
      [message],
      [{ ...result, startedAt: 999000, endedAt: 999000 }],
    );
    expect(replayed[0]).toMatchObject({ startedAt: 100000, endedAt: 100000 });
    const state = streamReducer(createInitialStreamState(), {
      type: "event",
      eventId: 1,
      receivedAt: null,
      event: {
        id: 1,
        type: "tool_call",
        data: { turn_id: "turn", tool: "exec", tool_call_id: "first", args: {} },
      },
    });
    expect(state.items[0]?.startedAt).toBeUndefined();
    expect(processDuration(processRows(state.items)[0] as ProcessGroup)).toBeUndefined();
  });
});
