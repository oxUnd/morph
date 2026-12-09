import type { StreamItem } from "./stream-reducer";

export type ToolItem = Extract<StreamItem, { kind: "tool" }>;
export type ArtifactItem = Extract<StreamItem, { kind: "artifact" }>;
export interface ToolRun {
  kind: "tool_run";
  id: string;
  turnId: string;
  tool: string;
  toolCallId: string;
  events: ToolItem[];
  artifacts: ArtifactItem[];
}
export type TranscriptRow = Exclude<StreamItem, { kind: "tool" }> | ToolRun;

export function toolPhase(item: ToolItem) {
  return item.phase ?? (item.result !== undefined ? "result" : "call");
}

export function isPlanTool(name: string): boolean {
  return name === "plan" || name === "update_plan";
}

function callKey(turnId: string, toolCallId: string) {
  return JSON.stringify([turnId, toolCallId]);
}

// A call owns one stable row at its first event. Later lifecycle events update
// that row; unrelated messages and other calls keep their relative positions.
export function toolRows(items: StreamItem[]): TranscriptRow[] {
  const rows: TranscriptRow[] = [];
  const calls = new Map<string, ToolRun[]>();
  const results = new Map<string, ToolRun>();
  for (const item of items) {
    if (item.kind === "tool") {
      const key = callKey(item.turnId, item.toolCallId);
      const candidates = item.toolCallId ? (calls.get(key) ?? []) : [];
      let run = candidates.find((candidate) => candidate.tool === item.tool);
      if (!run) {
        run = {
          kind: "tool_run",
          id: item.toolCallId
            ? `tool-run-${JSON.stringify([item.turnId, item.toolCallId, item.tool])}`
            : item.id,
          turnId: item.turnId,
          tool: item.tool,
          toolCallId: item.toolCallId,
          events: [],
          artifacts: [],
        };
        rows.push(run);
        if (item.toolCallId) calls.set(key, [...candidates, run]);
      }

      run.events.push(item);
      if (toolPhase(item) === "result") results.set(item.id, run);
    } else {
      rows.push(item);
    }
  }

  return rows.filter((item) => {
    if (item.kind !== "artifact") return true;
    const owner = item.toolCallId || item.artifact.generation?.tool_call_id;
    const tool = item.tool || item.artifact.generation?.tool;
    const agent = item.artifact.generation?.agent_id;
    if (agent && agent !== "/root") return true;
    const recorded = item.resultId ? results.get(item.resultId) : undefined;
    const candidates = owner
      ? (calls.get(callKey(item.turnId, owner)) ?? []).filter((run) => !tool || run.tool === tool)
      : [];
    const run = recorded ?? (candidates.length === 1 ? candidates[0] : undefined);
    if (
      !run ||
      run.turnId !== item.turnId ||
      (tool && tool !== run.tool) ||
      (owner && owner !== run.toolCallId)
    )
      return true;
    run.artifacts.push(item);
    return false;
  });
}
