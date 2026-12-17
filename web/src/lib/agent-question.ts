import type { CanvasQuestion } from "./canvas-question";
import type { CanvasRunState } from "./canvas-resources";
import type { StreamItem } from "./stream-reducer";
import { asRecord, spawnedAgentId } from "./tool-output";
import { toolPhase, toolRows } from "./tool-presentation";

type Assignment = Extract<StreamItem, { kind: "user" }>;

function canvasBinding(runId: unknown, nodeId: unknown) {
  if (
    typeof runId !== "string" ||
    !runId.trim() ||
    runId === "." ||
    runId === ".." ||
    typeof nodeId !== "string" ||
    !nodeId.trim()
  )
    return;
  return { runId, nodeId };
}

function bindingTool(tool: string) {
  return tool === "canvas_run" || tool === "canvas_result";
}

function legacyBinding(items: StreamItem[], turnId: string | null) {
  const calls = toolRows(
    items.filter(
      (item) => item.kind === "tool" && item.turnId === turnId && bindingTool(item.tool),
    ),
  );
  let pending: ReturnType<typeof canvasBinding>;
  for (const row of calls.reverse()) {
    if (row.kind !== "tool_run") continue;
    const request = row.events.find((event) => toolPhase(event) === "call");
    const args = asRecord(request?.args);
    // Older transcripts and explicit results use run_id and node_id.
    const pair =
      Array.isArray(args.node_ids) && args.node_ids.length === 1
        ? canvasBinding(args.request_id, args.node_ids[0])
        : canvasBinding(args.run_id, args.node_id);
    if (!pair) continue;
    const status = row.events.at(-1)?.status;
    if (status === "done") return pair;
    if (status === "running") pending ??= pair;
  }
  return pending;
}

function creativeLine(value: unknown) {
  if (typeof value !== "string") return;
  const line = value.trim().split(/\r?\n/)[0]?.trim();
  if (
    !line ||
    /(?:canvas_run|canvas_create|canvas_cancel|canvas_result|canvas_[a-f0-9]{16,}|node_id|run_id|tool_parameters|Chat already bound this Canvas step)/i.test(
      line,
    )
  )
    return;
  return line;
}

export function agentAssignment(
  parent: StreamItem[],
  items: StreamItem[],
  agentId: string,
  description = "",
  name = "",
) {
  const recorded = items.find((item): item is Assignment => item.kind === "user" && !item.feedback);
  const spawn = toolRows(
    parent.filter((item) => item.kind === "tool" && item.tool === "spawn_agent"),
  ).find(
    (row) =>
      row.kind === "tool_run" &&
      row.events.some((event) => spawnedAgentId(event.result) === agentId),
  );
  const args = asRecord(
    spawn?.kind === "tool_run"
      ? spawn.events.find((e) => toolPhase(e) === "call")?.args
      : undefined,
  );
  const dispatched = canvasBinding(args.canvas_run_id, args.canvas_node_id);
  const message = typeof args.message === "string" ? args.message : "";
  const initial = recorded?.text || message || description;
  const automatic = initial.startsWith("Chat already bound this Canvas step.");
  const legacy = /\brun_id\s*:/.test(initial) && /\bnode_id\s*:/.test(initial);
  const canvas =
    !!dispatched ||
    automatic ||
    legacy ||
    items.some(
      (item) =>
        item.kind === "tool" &&
        (!recorded || item.turnId === recorded.turnId) &&
        bindingTool(item.tool),
    );
  if (!recorded && !canvas && !initial) return;
  const first: Assignment = recorded ?? {
    kind: "user",
    id: `${agentId}:assignment:dispatch`,
    turnId: null,
    text: initial,
    delivery: "delivered",
  };
  const binding = dispatched ?? legacyBinding(items, first.turnId);
  const original =
    typeof args.message === "string" && args.message.startsWith(first.text)
      ? args.message
      : first.text;
  const owner =
    spawn &&
    parent.find((item) => item.kind === "user" && item.turnId === spawn.turnId && !item.feedback);
  const question =
    owner?.kind === "user"
      ? owner.questions?.find((q) => q.node_id === binding?.nodeId)
      : undefined;
  const scope = asRecord(args.assignment).scope;
  const label =
    creativeLine(scope) ||
    creativeLine(message) ||
    creativeLine(description) ||
    creativeLine(original) ||
    creativeLine(args.task_name) ||
    name.trim() ||
    agentId.split("/").at(-1) ||
    agentId;
  return { first, original, question, binding, dispatched, recorded, canvas, label };
}

type AssignmentInfo = NonNullable<ReturnType<typeof agentAssignment>>;
function boundQuestion(
  info: AssignmentInfo,
  run: CanvasRunState | undefined,
  agentId: string,
): CanvasQuestion | undefined {
  if (info.question) return info.question;
  if (!run || !info.binding) return;
  if (info.dispatched) {
    const saved = run.questions?.find((q) => q.node_id === info.dispatched?.nodeId);
    if (saved) return saved;
  }
  const step = run.steps.find(
    (step) =>
      step.node_id === info.binding?.nodeId &&
      step.agent_id === agentId &&
      step.turn_id === info.first.turnId,
  );
  if (!step) return;
  const saved = run.questions?.find((q) => q.node_id === step.node_id);
  if (saved) return saved;
  const modality = step.contract?.modality;
  if (!step.prompt) return;
  return {
    node_id: step.node_id,
    prompt: step.prompt,
    modality,
    target: true,
    again: false,
    settings: step.settings ?? {},
    references: [],
  };
}

export function assignmentItems(
  items: StreamItem[],
  info: AssignmentInfo | undefined,
  run: CanvasRunState | undefined,
  agentId: string,
) {
  if (!info) return items;
  const { first, original } = info;
  const question = boundQuestion(info, run, agentId);
  // Older automatic dispatches can outlive their run record. Only unwrap the
  // known runtime envelope, never split arbitrary delegated instructions.
  const direction = original.startsWith("Chat already bound this Canvas step.")
    ? original.match(/\nDirection:\n([\s\S]+?)\n\nCreative parameters:\n/)?.[1]
    : undefined;
  const prompt = question?.prompt?.trim()
    ? question.prompt
    : direction?.trim() || (info.canvas ? info.label : original);
  const display: CanvasQuestion | undefined = question
    ? { ...question, prompt, settings: { ...question.settings, count: 1 } }
    : info.canvas
      ? {
          node_id: info.binding?.nodeId ?? "",
          prompt,
          target: true,
          again: false,
          settings: {},
          references: [],
        }
      : undefined;
  if (info.recorded && !display && prompt === first.text) return items;
  const rows = info.recorded ? items : [first, ...items];
  return rows.map((item) =>
    item !== first
      ? item
      : {
          ...first,
          text: prompt,
          assignmentDetails: original !== prompt ? original : undefined,
          questions: display ? [display] : undefined,
        },
  );
}
