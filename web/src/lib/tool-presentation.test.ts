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

function checkOrder(items: StreamItem[]) {
  const rows = toolRows(items);
  expect(
    rows.flatMap((row) => (row.kind === "tool_run" ? [...row.events, ...row.artifacts] : [row])),
  ).toEqual(items);
  return rows;
}

describe("tool presentation ownership", () => {
  it("keeps adjacent call, output, result and files in one block with the original arguments", () => {
    const items = [call, stream, result, artifact, { ...artifact, id: "file-next" }];
    const original = structuredClone(items);
    const rows = checkOrder(items);
    expect(rows).toHaveLength(1);
    expect(rows[0]).toMatchObject({
      kind: "tool_run",
      id: "call",
      events: [call, stream, result],
      artifacts: [artifact, { ...artifact, id: "file-next" }],
      args: call.args,
    });
    expect(items).toEqual(original);
  });

  it("preserves parallel completion order and identifies each continuation by its original call", () => {
    const other = { ...call, id: "other-call", toolCallId: "test", args: { command: "test" } };
    const otherResult = { ...result, id: "other-result", toolCallId: "test" };
    const rows = checkOrder([call, other, result, otherResult]);
    expect(rows).toHaveLength(4);
    expect(rows[2]).toMatchObject({ kind: "tool_run", continuation: true, args: call.args });
    expect(rows[3]).toMatchObject({ kind: "tool_run", continuation: true, args: other.args });
  });

  it.each(["user", "reasoning", "final"] as const)(
    "never moves a result across an intervening %s",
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
      const rows = checkOrder([call, boundary, result, artifact]);
      expect(rows).toHaveLength(3);
      expect(rows[1]).toBe(boundary);
      expect(rows[2]).toMatchObject({
        kind: "tool_run",
        continuation: true,
        events: [result],
        artifacts: [artifact],
      });
    },
  );

  it("does not attach a late artifact to a different tool or guess ownership from proximity", () => {
    const other = { ...result, id: "other", toolCallId: "other", tool: "img_qa" };
    const late = checkOrder([result, other, artifact]);
    expect(late.at(-1)).toBe(artifact);
    expect(late[1]).toMatchObject({ kind: "tool_run", artifacts: [] });
    const unknown = { ...artifact, toolCallId: undefined };
    expect(checkOrder([result, unknown]).at(-1)).toBe(unknown);
  });

  it("keeps different turns, unknown call ids and child-agent artifacts separate", () => {
    expect(checkOrder([call, { ...result, turnId: "another" }])).toHaveLength(2);
    expect(
      checkOrder([
        { ...call, toolCallId: "" },
        { ...result, toolCallId: "" },
      ]),
    ).toHaveLength(2);
    const child = {
      ...artifact,
      artifact: { ...artifact.artifact, generation: { agent_id: "/root/child" } },
    };
    expect(checkOrder([result, child]).at(-1)).toBe(child);
    expect(toolRows([result])[0]).toMatchObject({ kind: "tool_run", continuation: true });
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
    const rows = checkOrder(mergeTranscript(stored, [live]));
    expect(rows).toHaveLength(1);
    expect(rows[0]).toMatchObject({
      kind: "tool_run",
      artifacts: [{ id: "live-file", resultId: "history-4" }],
    });
  });
});
