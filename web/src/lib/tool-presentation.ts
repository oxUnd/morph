import type { StreamItem } from "./stream-reducer";

export type ToolItem = Extract<StreamItem, { kind: "tool" }>;
export type ArtifactItem = Extract<StreamItem, { kind: "artifact" }>;
export interface ToolRun {
  kind: "tool_run";
  id: string;
  events: ToolItem[];
  artifacts: ArtifactItem[];
  args: unknown;
  continuation: boolean;
}
export type TranscriptRow = StreamItem | ToolRun;

export function toolPhase(item: ToolItem) {
  return item.phase ?? (item.result !== undefined ? "result" : "call");
}

function callKey(item: { turnId: string | null; toolCallId?: string }) {
  return item.toolCallId ? JSON.stringify([item.turnId, item.toolCallId]) : undefined;
}

// Only neighboring records can share a visual block. Flattening the blocks
// always recovers the original server-ordered records without moving a result.
export function toolRows(items: StreamItem[]): TranscriptRow[] {
  const rows: TranscriptRow[] = [];
  const calls = new Map<string, ToolItem>();
  for (const item of items) {
    const previous = rows.at(-1);
    if (item.kind === "tool") {
      const key = callKey(item);
      const phase = toolPhase(item);
      if (key && phase === "call") calls.set(key, item);
      const candidate = key ? calls.get(key) : undefined;
      const call = candidate?.tool === item.tool ? candidate : undefined;
      const last = previous?.kind === "tool_run" ? previous.events.at(-1) : undefined;
      if (
        key &&
        previous?.kind === "tool_run" &&
        last &&
        callKey(last) === key &&
        last.tool === item.tool &&
        !previous.artifacts.length &&
        toolPhase(last) !== "result" &&
        phase !== "call"
      ) {
        previous.events.push(item);
      } else {
        rows.push({
          kind: "tool_run",
          id: item.id,
          events: [item],
          artifacts: [],
          args: call?.args ?? item.args,
          continuation: phase !== "call",
        });
      }
    } else if (item.kind === "artifact" && previous?.kind === "tool_run") {
      const last = previous.events.at(-1);
      const owner = item.toolCallId || item.artifact.generation?.tool_call_id;
      const tool = item.tool || item.artifact.generation?.tool;
      const agent = item.artifact.generation?.agent_id;
      if (
        last &&
        toolPhase(last) === "result" &&
        (item.resultId === last.id || (owner && owner === last.toolCallId)) &&
        item.turnId === last.turnId &&
        (!tool || tool === last.tool) &&
        (!agent || agent === "/root")
      )
        previous.artifacts.push(item);
      else rows.push(item);
    } else {
      rows.push(item);
    }
  }
  return rows;
}
