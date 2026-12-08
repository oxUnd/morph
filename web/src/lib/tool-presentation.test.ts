import { describe, expect, it } from "vitest";
import type { StreamItem } from "./stream-reducer";
import { type ArtifactItem, type ToolItem, toolRows } from "./tool-presentation";
import { historyItems, mergeTranscript } from "./transcript";

const call: ToolItem = {
  kind: "tool",
  phase: "call",
  id: "call",
  turnId: "turn",
  tool: "exec",
  toolCallId: "compile",
  args: { command: "compile" },
  status: "running",
};
const stream: ToolItem = { ...call, id: "stream", phase: "stream", args: {}, stream: "Building" };
const result: ToolItem = {
  ...call,
  id: "result",
  phase: "result",
  args: {},
  result: { stdout: "Done" },
  status: "done",
};
const artifact: ArtifactItem = {
  kind: "artifact",
  id: "file",
  turnId: "turn",
  toolCallId: "compile",
  tool: "exec",
  artifact: {
    id: "file",
    turn_id: "turn",
    kind: "file",
    mime: "application/octet-stream",
    filename: "program",
    size_bytes: 10,
    url: "/api/artifacts/file",
  },
};

describe("tool presentation ownership", () => {
  it("keeps adjacent call, output, result and files in one block with the original arguments", () => {
    const items = [call, stream, result, artifact, { ...artifact, id: "file-next" }];
    const original = structuredClone(items);
    const rows = toolRows(items);
    expect(rows).toHaveLength(1);
    expect(rows[0]).toMatchObject({
      kind: "tool_run",
      events: [call, stream, result],
      artifacts: [artifact, { ...artifact, id: "file-next" }],
    });
    expect(items).toEqual(original);
  });

  it("keeps parallel invocations of the same tool in separate cards at their request positions", () => {
    const other = { ...call, id: "other-call", toolCallId: "test", args: { command: "test" } };
    const otherResult = { ...result, id: "other-result", toolCallId: "test" };
    const rows = toolRows([call, other, result, otherResult]);
    expect(rows).toHaveLength(2);
    expect(rows[0]).toMatchObject({ kind: "tool_run", events: [call, result] });
    expect(rows[1]).toMatchObject({ kind: "tool_run", events: [other, otherResult] });
  });

  it("keeps a stable identity when partial replay later recovers its request", () => {
    expect(toolRows([stream])[0]?.id).toBe(toolRows([call, stream, result])[0]?.id);
  });

  it("does not merge different tool names sharing a malformed call id or guess an ambiguous artifact owner", () => {
    const other = { ...call, id: "other", tool: "img_gen" };
    const ambiguous = { ...artifact, tool: undefined };
    const rows = toolRows([call, other, ambiguous, result]);
    expect(rows).toHaveLength(3);
    expect(rows[0]).toMatchObject({
      kind: "tool_run",
      tool: "exec",
      events: [call, result],
      artifacts: [],
    });
    expect(rows[1]).toMatchObject({
      kind: "tool_run",
      tool: "img_gen",
      events: [other],
      artifacts: [],
    });
    expect(rows[2]).toBe(ambiguous);
  });

  it("uses explicit ownership even when an artifact is replayed before its tool records", () => {
    const rows = toolRows([artifact, call, result]);
    expect(rows).toHaveLength(1);
    expect(rows[0]).toMatchObject({
      kind: "tool_run",
      events: [call, result],
      artifacts: [artifact],
    });
  });

  it.each(["user", "reasoning", "final"] as const)(
    "updates the existing card across an intervening %s while keeping the message in place",
    (kind) => {
      const boundary: StreamItem =
        kind === "reasoning"
          ? {
              kind,
              id: "boundary",
              turnId: "turn",
              source: "thought",
              open: false,
              text: "Reading",
            }
          : { kind, id: "boundary", turnId: "turn", text: "Intervening message" };
      const rows = toolRows([call, boundary, result, artifact]);
      expect(rows).toHaveLength(2);
      expect(rows[1]).toBe(boundary);
      expect(rows[0]).toMatchObject({
        kind: "tool_run",
        events: [call, result],
        artifacts: [artifact],
      });
    },
  );

  it("attaches a late artifact to its original call and never guesses ownership from proximity", () => {
    const other = { ...result, id: "other", toolCallId: "other", tool: "img_qa" };
    const late = toolRows([result, other, artifact]);
    expect(late).toHaveLength(2);
    expect(late[0]).toMatchObject({ kind: "tool_run", artifacts: [artifact] });
    expect(late[1]).toMatchObject({ kind: "tool_run", artifacts: [] });
    const unknown = { ...artifact, toolCallId: undefined };
    expect(toolRows([result, unknown]).at(-1)).toBe(unknown);
  });

  it("keeps different turns, unknown call ids and child-agent artifacts separate", () => {
    expect(toolRows([call, { ...result, turnId: "another" }])).toHaveLength(2);
    expect(
      toolRows([
        { ...call, toolCallId: "" },
        { ...result, toolCallId: "" },
      ]),
    ).toHaveLength(2);
    const child = {
      ...artifact,
      artifact: { ...artifact.artifact, generation: { agent_id: "/root/child" } },
    };
    expect(toolRows([result, child]).at(-1)).toBe(child);
    expect(toolRows([result])[0]).toMatchObject({ kind: "tool_run", events: [result] });
  });

  it("retains explicit history attachment ownership through live reconciliation even without call ids", () => {
    const stored = [
      {
        id: 4,
        sequence_no: 4,
        role: "tool",
        kind: "tool_result",
        tool_name: "exec",
        turn_id: "turn",
        content: "{}",
        token_count: 0,
        compressed: 0,
        created_at: 0,
        artifacts: [artifact.artifact],
      },
    ];
    const history = historyItems(stored);
    expect(history[1]).toMatchObject({ resultId: "history-4", tool: "exec" });
    const live = { ...artifact, id: "live-file", toolCallId: undefined, tool: undefined };
    const rows = toolRows(mergeTranscript(stored, [live]));
    expect(rows).toHaveLength(1);
    expect(rows[0]).toMatchObject({
      kind: "tool_run",
      artifacts: [{ id: "live-file", resultId: "history-4" }],
    });
  });
});
