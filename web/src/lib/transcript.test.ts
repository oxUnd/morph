import { describe, expect, it } from "vitest";
import type { ArtifactData, SessionMessage } from "@/types/api";
import { toolFailed, toolOutput } from "./tool-output";
import { historyItems, mergeTranscript } from "./transcript";

function message(id: number, role: string, content: string, extra = {}): SessionMessage {
  return {
    id,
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
      calls: [{ tool_call_id: "call", name: "exec", arguments: '{"command":"ls"}' }],
    }),
  }),
  message(3, "tool", JSON.stringify({ ok: true, data: { stdout: "a.c\nb.c", exit_code: 0 } }), {
    kind: "tool_result",
    tool_call_id: "call",
    tool_name: "exec",
  }),
  message(4, "assistant", "Found two files"),
];
const image: ArtifactData = {
  id: "artifact-image",
  turn_id: "turn",
  kind: "image",
  mime: "image/png",
  filename: "image.png",
  size_bytes: 5,
  url: "/api/artifacts/artifact-image",
};
describe("public runtime history presentation", () => {
  it("pairs calls/results and decodes nested stdout", () => {
    const tool = historyItems(history).find((item) => item.kind === "tool");
    expect(tool).toMatchObject({ tool: "exec", args: { command: "ls" }, status: "done" });
    expect(toolOutput(tool?.kind === "tool" ? tool.result : null)).toBe("a.c\nb.c");
    expect(toolFailed({ ok: true, data: { exit_code: 1 } })).toBe(true);
  });
  it("keeps earlier tool results without duplicating users and finals after recovery", () => {
    const items = mergeTranscript(history, [
      { kind: "user", id: "snapshot-user", turnId: "turn", text: "Inspect" },
      { kind: "final", id: "snapshot-final", turnId: "turn", text: "Found two files" },
    ]);
    expect(items.filter((item) => item.kind === "user")).toHaveLength(1);
    expect(items.filter((item) => item.kind === "tool")).toHaveLength(1);
    expect(items.filter((item) => item.kind === "final")).toHaveLength(1);
  });
  it("renders files only where the backend attached them and deduplicates live delivery", () => {
    const messages = history.map((item) =>
      item.role === "tool" ? { ...item, artifacts: [image] } : item,
    );
    const live = [{ kind: "artifact" as const, id: image.id, turnId: "turn", artifact: image }];
    const items = mergeTranscript(messages, live);
    expect(items.map((item) => item.kind)).toEqual([
      "user",
      "reasoning",
      "tool",
      "artifact",
      "final",
    ]);
    expect(items.filter((item) => item.kind === "artifact")).toHaveLength(1);
    expect(historyItems(history).filter((item) => item.kind === "artifact")).toHaveLength(0);
  });
});

it("keeps live process details before the final when persisted history catches up", () => {
  const items = mergeTranscript(history, [
    { kind: "user", id: "user", turnId: "turn", text: "Inspect" },
    {
      kind: "reasoning",
      id: "thinking",
      turnId: "turn",
      text: "Checking files",
      source: "thought",
      open: false,
    },
    {
      kind: "tool",
      id: "tool",
      turnId: "turn",
      tool: "exec",
      toolCallId: "call",
      args: { command: "ls" },
      status: "done",
    },
    {
      kind: "reasoning",
      id: "summary",
      turnId: "turn",
      text: "Ready to answer",
      source: "thought",
      open: false,
    },
    { kind: "final", id: "final", turnId: "turn", text: "Found two files" },
  ]);
  expect(items.map((item) => item.kind)).toEqual([
    "user",
    "reasoning",
    "tool",
    "reasoning",
    "final",
  ]);
});

it("preserves server feedback when live answers merge into paged history", () => {
  const stored = message(7, "assistant", "Answer", {
    feedback_id: "7.digest",
    feedback_rating: "up",
  });
  const live = [{ kind: "final" as const, id: "live-final", turnId: "turn", text: "Answer" }];
  expect(mergeTranscript([stored], live)).toEqual([
    { ...live[0], feedbackId: "7.digest", feedbackRating: "up" },
  ]);
  expect(mergeTranscript([{ ...stored, feedback_rating: null }], live)[0]).toMatchObject({
    id: "live-final",
    feedbackId: "7.digest",
    feedbackRating: null,
  });
  const items = mergeTranscript([message(6, "assistant", "Earlier"), stored], live);
  expect(items.find((item) => item.id === "live-final")).toMatchObject({ feedbackId: "7.digest" });
});

it("preserves earlier persisted reasoning when live updates follow a feedback boundary", () => {
  const messages = [
    ...history.slice(0, 3),
    message(4, "user", "Revised input", { payload_json: { source: "user" } }),
    message(5, "assistant", "Persisted revised reasoning", {
      kind: "assistant_tool_calls",
      payload_json: { calls: [{ tool_call_id: "revised", name: "vid_gen", arguments: "{}" }] },
    }),
  ];
  const merged = mergeTranscript(messages, [
    {
      kind: "user",
      id: "feedback",
      turnId: "turn",
      text: "Revised input",
      feedback: true,
      delivery: "delivered",
    },
    {
      kind: "reasoning",
      id: "new-reasoning",
      turnId: "turn",
      text: "Live revised reasoning",
      source: "reasoning",
      open: false,
    },
    {
      kind: "tool",
      id: "new-tool",
      turnId: "turn",
      tool: "vid_gen",
      toolCallId: "revised",
      args: {},
      status: "running",
    },
  ]);
  expect(merged.map((item) => item.kind)).toEqual([
    "user",
    "reasoning",
    "tool",
    "user",
    "reasoning",
    "tool",
  ]);
  expect(merged[1]).toMatchObject({ text: "Reading source" });
  expect(merged[3]).toMatchObject({ text: "Revised input", delivery: "delivered" });
  expect(merged[4]).toMatchObject({ text: "Live revised reasoning" });
});
