import { expect, it } from "vitest";
import { agentAssignment, assignmentItems } from "./agent-question";
import type { CanvasRunState } from "./canvas-resources";
import type { StreamItem } from "./stream-reducer";

const agent = "/root/color";
const first = {
  kind: "user",
  id: "assignment",
  turnId: "child",
  text: "Claim and save the output",
} as const;
const followup = { ...first, id: "later", turnId: "followup", text: "Revise" };
const claim = {
  kind: "tool",
  tool: "canvas_run",
  id: "claim",
  turnId: "child",
  toolCallId: "claim",
  args: { run_id: "run", node_id: "color" },
  status: "done",
} as const;
const items: StreamItem[] = [first, claim, followup];
const run: CanvasRunState = {
  request: { node_ids: ["color"], revision: "1", request_id: "run" },
  completed: 1,
  total: 1,
  status: "completed",
  steps: [
    {
      node_id: "color",
      turn_id: "child",
      agent_id: agent,
      prompt: "Write a color slogan",
      contract: { modality: "text" },
      status: "completed",
    },
  ],
};
it("recovers legacy assignments only from the matching agent, turn and node", () => {
  const info = agentAssignment([], items, agent);
  expect(info?.binding).toEqual({ runId: "run", nodeId: "color" });
  const rows = assignmentItems(items, info, run, agent);
  expect(rows[0]).toMatchObject({
    text: "Write a color slogan",
    assignmentDetails: first.text,
    questions: [{ node_id: "color", modality: "text" }],
  });
  expect(rows[2]).toBe(followup);
  expect(assignmentItems(items, info, run, "/root/other")).toBe(items);
  expect(
    assignmentItems(
      items,
      info,
      { ...run, steps: run.steps.map((step) => ({ ...step, turn_id: "another" })) },
      agent,
    ),
  ).toBe(items);
});
it("matches a parent dispatch to one variant and preserves the original batch", () => {
  const q = {
    node_id: "color",
    prompt: "Make color artwork",
    modality: "image" as const,
    settings: { count: 3 },
    references: [],
    target: true,
    again: false,
  };
  const spawn = {
    ...claim,
    tool: "spawn_agent",
    turnId: "main",
    args: { canvas_node_id: "color", canvas_run_id: "run" },
  };
  const parent: StreamItem[] = [
    { ...first, turnId: "main", questions: [{ ...q, node_id: "other", prompt: "Other" }, q] },
    spawn,
    { ...spawn, id: "result", args: {}, result: { data: { agent_id: agent } } },
  ];
  const info = agentAssignment(parent, [first], agent);
  expect(assignmentItems([first], info, undefined, agent)[0]).toMatchObject({
    text: q.prompt,
    questions: [{ settings: { count: 1 } }],
  });
  expect(q.settings.count).toBe(3);
});
it("only unwraps a known Canvas envelope without a linked run", () => {
  const body = "\nDirection:\nWrite one line\n\nCreative parameters:\n{}";
  const display = (text: string) => {
    const source = [{ ...first, text }];
    return assignmentItems(source, agentAssignment([], source, agent), undefined, agent)[0];
  };
  expect(display(body)).toMatchObject({ text: body });
  const full = `Chat already bound this Canvas step.${body}`;
  expect(display(full)).toMatchObject({ text: "Write one line", assignmentDetails: full });
});

it("uses a successful retry when the first claim had only a node and no run ID", () => {
  const failed = {
    ...claim,
    id: "early",
    toolCallId: "early",
    args: { node_id: "color", request_id: "pending" },
    status: "running",
  } as const;
  const attempts: StreamItem[] = [
    first,
    failed,
    { ...failed, id: "error", phase: "result", args: {}, status: "error" },
    { ...claim, phase: "call", status: "running" },
    { ...claim, id: "ok", phase: "result", args: {}, status: "done" },
  ];
  const info = agentAssignment([], attempts, agent);
  expect(info?.binding).toEqual({ runId: "run", nodeId: "color" });
  expect(assignmentItems(attempts, info, run, agent)[0]).toMatchObject({
    text: "Write a color slogan",
  });
});

it("ignores failed and unrelated calls even with complete IDs", () => {
  const later = {
    ...claim,
    id: "later",
    toolCallId: "later",
    args: { run_id: "wrong", node_id: "other" },
  };
  const events: StreamItem[] = [
    first,
    claim,
    { ...later, phase: "call", status: "running" },
    { ...later, phase: "result", status: "error", args: {} },
    { ...later, turnId: "followup" },
  ];
  expect(agentAssignment([], events, agent)?.binding).toEqual({ runId: "run", nodeId: "color" });
  expect(agentAssignment([], [first, ...events.slice(2)], agent)?.binding).toBeUndefined();
});
