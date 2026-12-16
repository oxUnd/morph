import { toolDisplayName } from "./tool-labels";
import { asRecord, parseJson, spawnedAgentId, toolOutput, toolSummary } from "./tool-output";
import {
  isPlanTool,
  type ToolItem,
  type ToolRun,
  type TranscriptRow,
  toolPhase,
} from "./tool-presentation";

export interface ToolActivityStep {
  id: string;
  name: string;
  detail: string;
  output: string;
  status: ToolItem["status"];
  startedAt?: number;
  endedAt?: number;
}

export interface ToolActivity extends ToolActivityStep {
  previous?: ToolActivityStep;
  additionalRunning: number;
}

function resultEvent(run: ToolRun) {
  return run.events.filter((event) => toolPhase(event) === "result").at(-1);
}

function running(run: ToolRun): boolean {
  return (resultEvent(run) ?? run.events.at(-1))?.status === "running";
}

function readableOutput(value: unknown, depth = 0): string {
  if (depth > 3) return "";
  const parsed = parseJson(value);
  if (typeof parsed === "string") return parsed;
  if (!parsed || typeof parsed !== "object") return typeof value === "string" ? value : "";
  const output = toolOutput(parsed);
  if (output) return readableOutput(output, depth + 1);
  const record = asRecord(parsed);
  const content = record.content ?? asRecord(record.data).content;
  return Array.isArray(content)
    ? content
        .map((part) => asRecord(part).text)
        .filter((text) => typeof text === "string")
        .join("\n")
    : "";
}

function latestOutput(run: ToolRun): string {
  const result = resultEvent(run);
  const text =
    readableOutput(result?.result) ||
    run.events
      .filter((event) => toolPhase(event) === "stream")
      .map((event) => event.stream || toolOutput(event.result))
      .join("");
  // biome-ignore lint/suspicious/noControlCharactersInRegex: remove ANSI terminal styling from the compact text preview
  const plain = text.replace(/\u001b\[[0-?]*[ -/]*[@-~]/g, "").trimEnd();
  const tail = plain.slice(-8192);
  const start = Math.max(tail.lastIndexOf("\n"), tail.lastIndexOf("\r")) + 1;
  const line = tail.slice(start).replace(/\t/g, " ").trim();
  return line.length > 512 ? `${line.slice(0, 512)}…` : line;
}

function activityStep(run: ToolRun): ToolActivityStep {
  const result = resultEvent(run);
  const request = run.events.find((event) => toolPhase(event) === "call");
  const args = asRecord(request?.args ?? run.events.at(-1)?.args);
  const detail =
    run.tool === "spawn_agent"
      ? spawnedAgentId(result?.result)
      : toolSummary(args) ||
        (typeof args.agent_id === "string" ? args.agent_id : "") ||
        (typeof args.question === "string" ? args.question : "") ||
        (Array.isArray(args.urls)
          ? args.urls.filter((url) => typeof url === "string").join(", ")
          : "");
  return {
    id: run.id,
    name: toolDisplayName(run.tool, args),
    detail: detail.replace(/\s+/g, " ").trim(),
    output: latestOutput(run),
    status: (result ?? run.events.at(-1))?.status ?? "running",
    startedAt: request?.startedAt,
    endedAt: result?.endedAt,
  };
}

export function currentToolActivity(rows: TranscriptRow[]): ToolActivity | undefined {
  const runs = rows.filter(
    (row): row is ToolRun => row.kind === "tool_run" && !isPlanTool(row.tool),
  );
  // Runs are anchored to their first event. Later output never selects an older call.
  const run = runs.at(-1);
  if (!run) return undefined;
  const previous = runs.at(-2);
  return {
    ...activityStep(run),
    previous: previous && activityStep(previous),
    additionalRunning: runs.filter((other) => other.id !== run.id && running(other)).length,
  };
}
