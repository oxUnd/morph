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

function legacyBinding(items: StreamItem[], turnId: string | null) {
  const calls = toolRows(
    items.filter(
      (item) =>
        item.kind === "tool" &&
        item.turnId === turnId &&
        (item.tool === "canvas_run" || item.tool === "canvas_result"),
    ),
  );
  let pending: ReturnType<typeof canvasBinding>;
  for (const row of calls.reverse()) {
    if (row.kind !== "tool_run") continue;
    const request = row.events.find((event) => toolPhase(event) === "call");
    const args = asRecord(request?.args);
    const pair = canvasBinding(args.run_id, args.node_id);
    if (!pair) continue;
    const status = row.events.at(-1)?.status;
    if (status === "done") return pair;
    if (status === "running") pending ??= pair;
  }
  return pending;
}

export function agentAssignment(parent: StreamItem[], items: StreamItem[], agentId: string) {
  const first = items.find((item): item is Assignment => item.kind === "user" && !item.feedback);
  if (!first) return;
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
  const binding =
    canvasBinding(args.canvas_run_id, args.canvas_node_id) ?? legacyBinding(items, first.turnId);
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
  return { first, original, question, binding };
}

type AssignmentInfo = NonNullable<ReturnType<typeof agentAssignment>>;
function boundQuestion(
  info: AssignmentInfo,
  run: CanvasRunState | undefined,
  agentId: string,
): CanvasQuestion | undefined {
  if (info.question) return info.question;
  if (!run || !info.binding) return;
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
  if (!step.prompt || !modality) return;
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
  const prompt = question?.prompt || direction || original;
  if (!question && prompt === first.text) return items;
  return items.map((item) =>
    item !== first
      ? item
      : {
          ...first,
          text: prompt,
          assignmentDetails: original !== prompt ? original : undefined,
          questions: question
            ? [{ ...question, settings: { ...question.settings, count: 1 } }]
            : undefined,
        },
  );
}
