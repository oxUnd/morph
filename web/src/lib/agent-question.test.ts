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
it("matches single-card execution and ignores cancellation as an assignment", () => {
  const current = {
    ...claim,
    tool: "canvas_run",
    args: { request_id: "run", revision: "0", node_ids: ["color"] },
  };
  const info = agentAssignment([], [first, current], agent);
  expect(info?.binding).toEqual({ runId: "run", nodeId: "color" });
  expect(assignmentItems([first, current], info, run, agent)[0]).toMatchObject({
    text: "Write a color slogan",
  });
  const cancel = { ...claim, tool: "canvas_cancel", args: { run_id: "run", node_id: "color" } };
  expect(agentAssignment([], [first, cancel], agent)?.canvas).toBe(false);
});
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
  expect(assignmentItems(items, info, run, "/root/other")[0]).toMatchObject({ text: first.text });
  expect(
    assignmentItems(
      items,
      info,
      { ...run, steps: run.steps.map((step) => ({ ...step, turn_id: "another" })) },
      agent,
    )[0],
  ).toMatchObject({ text: first.text });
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

it("recovers a dispatched Canvas snapshot when interrupted before the first child event", () => {
  const call = {
    ...claim,
    tool: "spawn_agent",
    turnId: "main",
    args: { canvas_run_id: "run", canvas_node_id: "color", message: "Assigned work" },
  };
  const parent: StreamItem[] = [
    call,
    { ...call, id: "result", args: {}, result: { data: { agent_id: agent } } },
  ];
  const saved: CanvasRunState = {
    ...run,
    status: "cancelled",
    steps: [],
    questions: [
      {
        node_id: "color",
        prompt: "Design a cover",
        modality: "image",
        target: true,
        again: false,
        references: [],
        settings: {},
      },
    ],
  };
  const rows = assignmentItems([], agentAssignment(parent, [], agent), saved, agent);
  expect(rows).toHaveLength(1);
  expect(rows[0]).toMatchObject({ text: "Design a cover", assignmentDetails: "Assigned work" });
});

it("uses the creative scope before execution and replaces it in place with the saved prompt", () => {
  const spawn = {
    ...claim,
    turnId: "main",
    tool: "spawn_agent",
    args: {
      canvas_run_id: "run",
      canvas_node_id: "color",
      assignment: { scope: "Write one color slogan." },
      message: "Use canvas_run with node_id: color",
    },
  };
  const parent: StreamItem[] = [
    spawn,
    { ...spawn, id: "result", args: {}, result: { data: { agent_id: agent } } },
  ];
  const before = agentAssignment(parent, [], agent);
  const fallback = assignmentItems([], before, undefined, agent);
  expect(fallback).toHaveLength(1);
  expect(fallback[0]).toMatchObject({
    text: "Write one color slogan.",
    questions: [{ node_id: "color", prompt: "Write one color slogan." }],
    assignmentDetails: spawn.args.message,
  });
  const after = assignmentItems([first], agentAssignment(parent, [first], agent), run, agent);
  expect(after).toHaveLength(1);
  expect(after[0]).toMatchObject({ text: "Write a color slogan" });
});
it("retains a legacy task description without a worker turn or execution metadata", () => {
  const description = "Write a rhythm slogan.\nrun_id: example\nnode_id: rhythm";
  const rows = assignmentItems([], agentAssignment([], [], agent, description), undefined, agent);
  expect(rows).toHaveLength(1);
  expect(rows[0]).toMatchObject({
    text: "Write a rhythm slogan.",
    questions: [{ prompt: "Write a rhythm slogan." }],
    assignmentDetails: description,
  });
});
it("uses a task name for a partial Canvas instruction with no direction", () => {
  const description = "Chat already bound this Canvas step.\nDirection:\n";
  const rows = assignmentItems(
    [],
    agentAssignment([], [], agent, description, "Color slogan"),
    undefined,
    agent,
  );
  expect(rows[0]).toMatchObject({ text: "Color slogan", assignmentDetails: description });
});
