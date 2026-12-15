import { describe, expect, it } from "vitest";
import type { ArtifactData, SessionMessage } from "@/types/api";
import type { StreamItem } from "./stream-reducer";
import { toolOutput } from "./tool-output";
import { historyItems, mergeTranscript } from "./transcript";

function message(id: number, role: string, content: string, extra = {}): SessionMessage {
  return {
    id,
    sequence_no: id,
    role,
    content,
    turn_id: "turn",
    token_count: 0,
    compressed: 0,
    created_at: 0,
    ...extra,
  };
}
const history = [
  message(1, "user", "Inspect"),
  message(2, "assistant", "Reading source", {
    kind: "assistant_tool_calls",
    payload_json: JSON.stringify({
      reasoning_content: "Check the files",
      calls: [{ tool_call_id: "call", name: "exec", arguments: '{"command":"ls"}' }],
    }),
  }),
  message(3, "user", "Use the revised directory", {
    payload_json: JSON.stringify({ source: "user" }),
  }),
  message(4, "tool", JSON.stringify({ ok: true, data: { stdout: "a.c\nb.c", exit_code: 0 } }), {
    kind: "tool_result",
    tool_call_id: "call",
    tool_name: "exec",
  }),
  message(5, "assistant", "Found two files"),
];

describe("server ordered transcript", () => {
  it("restores recorded reasoning before the final answer without duplicating live events", () => {
    const messages = [
      message(6, "assistant", "Done", {
        kind: "assistant_message",
        payload_json: JSON.stringify({ reasoning_content: "Summary" }),
      }),
    ];
    const rows = historyItems(messages);
    expect(rows).toMatchObject([
      { kind: "reasoning", source: "reasoning", text: "Summary", open: false },
      { kind: "final", text: "Done" },
    ]);
    expect(
      mergeTranscript(
        messages,
        rows.map((row) => ({ ...row, id: `live-${row.id}` })),
      ),
    ).toHaveLength(2);
  });

  it("does not present system summaries or background receipts as reflections", () => {
    expect(
      historyItems([
        message(1, "system", "Summary", { kind: "compaction_summary" }),
        message(2, "system", "Receipt", { kind: "background_receipt" }),
        message(3, "system", "Try again", { kind: "reflection" }),
      ]),
    ).toMatchObject([{ kind: "reflection", text: "Try again" }]);
  });

  it("keeps tool calls, consumed input and results at their separate history sequences", () => {
    const rows = historyItems([...history].reverse());
    expect(rows.map((item) => item.kind)).toEqual([
      "user",
      "reasoning",
      "reasoning",
      "tool",
      "user",
      "tool",
      "final",
    ]);
    expect(rows[1]).toMatchObject({ source: "reasoning", text: "Check the files" });
    expect(rows[2]).toMatchObject({ source: "thought", text: "Reading source" });
    expect(rows[3]).toMatchObject({ phase: "call", args: { command: "ls" } });
    expect(rows[4]).toMatchObject({ text: "Use the revised directory" });
    expect(rows[5]).toMatchObject({ phase: "result", status: "done" });
    expect(toolOutput(rows[5]?.kind === "tool" ? rows[5].result : null)).toBe("a.c\nb.c");
  });

  it("restores a partial replay from its explicit tool-call identity without moving it", () => {
    const live: StreamItem[] = [
      {
        kind: "reasoning",
        id: "partial",
        turnId: "turn",
        source: "reasoning",
        callAnchor: "call",
        text: "files",
        open: false,
      },
      {
        kind: "tool",
        phase: "call",
        id: "call-live",
        turnId: "turn",
        tool: "exec",
        toolCallId: "call",
        args: {},
        status: "running",
      },
    ];
    const merged = mergeTranscript(history, live);
    expect(merged.find((item) => item.id === "partial")).toMatchObject({
      text: "Check the files",
      callAnchor: "call",
    });
    expect(
      merged.filter((item) => item.kind === "reasoning" && item.source === "reasoning"),
    ).toHaveLength(1);
    expect(
      merged.filter((item) => ["partial", "call-live"].includes(item.id)).map((item) => item.id),
    ).toEqual(["partial", "call-live"]);
  });

  it("never groups interleaved history by turn ID", () => {
    const rows = historyItems([
      message(1, "assistant", "A first", { turn_id: "A" }),
      message(2, "assistant", "B first", { turn_id: "B" }),
      message(3, "assistant", "A second", { turn_id: "A" }),
    ]);
    expect(rows.map((item) => "text" in item && item.text)).toEqual([
      "A first",
      "B first",
      "A second",
    ]);
    expect(mergeTranscript([], rows)).toEqual(rows);
    expect(
      mergeTranscript(
        [
          message(1, "assistant", "A first", { turn_id: "A" }),
          message(2, "assistant", "B first", { turn_id: "B" }),
          message(3, "assistant", "A second", { turn_id: "A" }),
        ],
        rows,
      ).map((item) => item.id),
    ).toEqual(rows.map((item) => item.id));
  });

  it("preserves live delivery order when parallel results differ from persisted call order", () => {
    const live: StreamItem[] = [
      {
        kind: "tool",
        phase: "call",
        id: "call",
        turnId: "turn",
        tool: "exec",
        toolCallId: "call",
        args: {},
        status: "running",
      },
      {
        kind: "user",
        id: "feedback",
        turnId: "turn",
        feedback: true,
        text: "Use the revised directory",
      },
      {
        kind: "tool",
        phase: "result",
        id: "result",
        turnId: "turn",
        tool: "exec",
        toolCallId: "call",
        args: {},
        status: "done",
        result: "Files",
      },
      { kind: "final", id: "final", turnId: "other", text: "Other turn finished" },
      {
        kind: "reasoning",
        id: "later",
        turnId: "turn",
        source: "reasoning",
        open: false,
        text: "Continue",
      },
    ];
    const merged = mergeTranscript(history, live);
    const liveIds = new Set(live.map((item) => item.id));
    expect(merged.filter((item) => liveIds.has(item.id)).map((item) => item.id)).toEqual(
      live.map((item) => item.id),
    );
    expect(merged.filter((item) => item.kind === "tool")).toHaveLength(2);
    expect(merged.filter((item) => item.kind === "user")).toHaveLength(2);
  });

  it("fills historical gaps between shared rows without moving live rows", () => {
    const live: StreamItem[] = [
      { kind: "user", id: "user", turnId: "turn", text: "Inspect" },
      { kind: "final", id: "final", turnId: "turn", text: "Found two files" },
    ];
    const merged = mergeTranscript(history, live);
    expect(merged[0]?.id).toBe("user");
    expect(merged.at(-1)?.id).toBe("final");
    expect(merged.filter((item) => item.kind === "tool").map((item) => item.phase)).toEqual([
      "call",
      "result",
    ]);
  });

  it("does not append retained earlier replies after a recent page", () => {
    const live: StreamItem[] = [
      { kind: "final", id: "first", turnId: "first", text: "Script outline" },
      { kind: "final", id: "second", turnId: "second", text: "Video ready" },
      { kind: "final", id: "third", turnId: "third", text: "Sound ready" },
    ];
    const page = [
      message(110, "assistant", "Video ready", { turn_id: "second" }),
      message(127, "assistant", "Sound ready", { turn_id: "third" }),
    ];
    const merged = mergeTranscript(page, live);
    expect(merged.map((item) => item.id)).toEqual(["first", "second", "third"]);
    expect(mergeTranscript(page.slice(1), merged)).toEqual(merged);
    expect(
      mergeTranscript(
        [message(4, "assistant", "Script outline", { turn_id: "first" }), ...page],
        merged,
      ),
    ).toEqual(merged);
  });

  it("keeps identical text from separate server records", () => {
    const messages = [message(1, "assistant", "Same"), message(2, "assistant", "Same")];
    const live: StreamItem[] = [
      { kind: "final", id: "event-1", turnId: "turn", text: "Same", eventKey: "runtime:1" },
      { kind: "final", id: "event-2", turnId: "turn", text: "Same", eventKey: "runtime:2" },
    ];
    expect(mergeTranscript(messages, live).map((item) => item.id)).toEqual(["event-1", "event-2"]);
    expect(mergeTranscript(messages.slice(0, 1), live)).toHaveLength(2);
  });

  it("updates feedback metadata without replacing answer text or moving the answer", () => {
    const live: StreamItem[] = [
      { kind: "final", id: "live-final", turnId: "turn", text: "Answer" },
    ];
    const stored = message(7, "assistant", "Answer", {
      feedback_id: "7.digest",
      feedback_rating: "up",
    });
    expect(mergeTranscript([stored], live)).toEqual([
      { ...live[0], feedbackId: "7.digest", feedbackRating: "up" },
    ]);
    expect(mergeTranscript([{ ...stored, feedback_rating: null }], live)[0]).toMatchObject({
      id: "live-final",
      text: "Answer",
      feedbackRating: null,
    });
  });

  it("attaches a restored file after its result without collecting it into another turn", () => {
    const artifact: ArtifactData = {
      id: "image",
      turn_id: "turn",
      kind: "image",
      mime: "image/png",
      filename: "image.png",
      size_bytes: 5,
      url: "/api/artifacts/image",
    };
    const stored = history.map((item) =>
      item.role === "tool" ? { ...item, artifacts: [artifact] } : item,
    );
    const rows = mergeTranscript(stored, [
      { kind: "artifact", id: "live-image", turnId: "turn", artifact },
    ]);
    expect(rows.filter((item) => item.kind === "artifact")).toHaveLength(1);
    expect(rows.map((item) => item.kind)).toEqual([
      "user",
      "reasoning",
      "reasoning",
      "tool",
      "user",
      "tool",
      "artifact",
      "final",
    ]);
  });

  it("retains the exact live subsequence across many interleaved turns and page windows", () => {
    const live: StreamItem[] = Array.from({ length: 40 }, (_, index) => ({
      kind: "final",
      id: `live-${index}`,
      turnId: `turn-${index % 3}`,
      text: `Output ${index}`,
    }));
    const ids = new Set(live.map((item) => item.id));
    for (let start = 0; start < 30; start += 3) {
      const page = live.slice(start, start + 10).map((item, offset) =>
        message(start + offset + 1, "assistant", "text" in item ? item.text : "", {
          turn_id: item.turnId,
        }),
      );
      expect(
        mergeTranscript(page, live)
          .filter((item) => ids.has(item.id))
          .map((item) => item.id),
      ).toEqual(live.map((item) => item.id));
    }
  });
});

it("keeps a restored primary prompt ahead of unmatched early replay text without regrouping events", () => {
  const live: StreamItem[] = [
    {
      kind: "reasoning",
      id: "early",
      turnId: "A",
      source: "thought",
      text: "Unpersisted early stream",
      open: false,
    },
    { kind: "final", id: "B", turnId: "B", text: "B finished" },
    {
      kind: "tool",
      phase: "call",
      id: "call",
      turnId: "A",
      tool: "exec",
      toolCallId: "call",
      args: {},
      status: "running",
    },
  ];
  const stored = [
    message(1, "user", "Initial input", { turn_id: "A" }),
    message(2, "assistant", "", {
      turn_id: "A",
      kind: "assistant_tool_calls",
      payload_json: JSON.stringify({
        calls: [{ tool_call_id: "call", name: "exec", arguments: "{}" }],
      }),
    }),
  ];
  const merged = mergeTranscript(stored, live);
  expect(merged.map((item) => item.id)).toEqual(["history-1", "early", "B", "call"]);
});

it("keeps all older history before an unpersisted replay prefix from a later request", () => {
  const live: StreamItem[] = [
    {
      kind: "reasoning",
      id: "late-prefix",
      turnId: "later",
      source: "thought",
      text: "Late unpersisted prefix",
      open: false,
    },
    {
      kind: "tool",
      phase: "call",
      id: "later-call",
      turnId: "later",
      tool: "exec",
      toolCallId: "later-call",
      args: {},
      status: "running",
    },
  ];
  const messages = [
    message(1, "user", "Initial request", { turn_id: "first" }),
    message(4, "assistant", "Earlier answer", { turn_id: "first" }),
    message(128, "user", "Later request", { turn_id: "later" }),
    message(129, "assistant", "", {
      turn_id: "later",
      kind: "assistant_tool_calls",
      payload_json: JSON.stringify({
        calls: [{ tool_call_id: "later-call", name: "exec", arguments: "{}" }],
      }),
    }),
  ];
  expect(mergeTranscript(messages, live).map((item) => item.id)).toEqual([
    "history-1",
    "history-4",
    "history-128",
    "late-prefix",
    "later-call",
  ]);
});
