import { msg } from "@/i18n";
import type { SessionMessage } from "@/types/api";
import { agentMailItems } from "./agent-mail";
import { questionText } from "./canvas-question";
import { fileMessageDisplay } from "./message-files";
import { completedPlanItems, type PlanState, planStateAfterResult } from "./plan-state";
import type { StreamItem } from "./stream-reducer";
import { asRecord, parseJson, toolFailed } from "./tool-output";

export function historyItems(messages: SessionMessage[]): StreamItem[] {
  const items: StreamItem[] = [];
  let plan: PlanState | null = null;
  for (const message of [...messages].sort(
    (a, b) => Number(a.sequence_no ?? a.id) - Number(b.sequence_no ?? b.id),
  )) {
    const firstItem = items.length;
    const turnId = message.turn_id ?? "";
    const id = `history-${message.sequence_no ?? message.id}`;
    const payload = asRecord(message.payload_json);
    const calls = Array.isArray(payload.calls) ? payload.calls : [];
    const callAnchor =
      message.kind === "assistant_tool_calls"
        ? String(asRecord(calls[0]).tool_call_id ?? "") || undefined
        : undefined;
    if (
      message.role === "assistant" &&
      typeof payload.reasoning_content === "string" &&
      payload.reasoning_content.trim()
    )
      items.push({
        kind: "reasoning",
        id: `${id}-reasoning`,
        turnId,
        text: payload.reasoning_content,
        source: "reasoning",
        callAnchor,
        open: false,
      });
    if (message.role === "user" && payload.source === "agent_mail") {
      items.push(...agentMailItems(message.content, turnId, id));
    } else if (message.role === "user") {
      items.push({
        kind: "user",
        id,
        turnId,
        text: questionText(message.canvas_questions, fileMessageDisplay(message.content)),
        questions: message.canvas_questions,
        delivery: "delivered",
        feedback: payload.source === "user",
      });
    } else if (message.kind === "assistant_tool_calls") {
      if (message.content?.trim())
        items.push({
          kind: "reasoning",
          id: `${id}-thought`,
          turnId,
          text: message.content,
          source: "thought",
          callAnchor,
          open: false,
        });
      for (const call of calls) {
        const entry = asRecord(call);
        const callId = String(entry.tool_call_id ?? "");
        items.push({
          kind: "tool",
          phase: "call",
          id: `${id}-${callId}`,
          turnId,
          tool: String(entry.name ?? msg("common.tool")),
          toolCallId: callId,
          args: parseJson(entry.arguments ?? entry.input),
          status: "stopped",
        });
      }
    } else if (message.role === "tool") {
      const result = parseJson(message.content);
      const item: Extract<StreamItem, { kind: "tool" }> = {
        kind: "tool",
        phase: "result",
        id,
        turnId,
        tool: message.tool_name ?? msg("common.tool"),
        toolCallId: message.tool_call_id ?? "",
        args: {},
        result,
        status: toolFailed(result) ? "error" : "done",
      };
      items.push(item);
      const updated = planStateAfterResult(item, items, plan);
      items.push(...completedPlanItems(plan, updated, item));
      plan = updated;
    } else if (message.role === "assistant" && message.content) {
      items.push({
        kind: "final",
        id,
        turnId,
        text: message.content,
        feedbackId: message.feedback_id,
        feedbackRating: message.feedback_rating,
      });
    } else if (message.role === "system" && message.kind === "reflection" && message.content) {
      items.push({ kind: "reflection", id, turnId, text: message.content });
    }
    for (const artifact of message.artifacts ?? []) {
      items.push({
        kind: "artifact",
        id: artifact.id,
        turnId: artifact.turn_id,
        artifact,
        resultId: message.role === "tool" ? id : undefined,
        toolCallId:
          (message.role === "tool" ? message.tool_call_id : undefined) ||
          artifact.generation?.tool_call_id,
        tool:
          (message.role === "tool" ? message.tool_name : undefined) || artifact.generation?.tool,
      });
    }
    if (Number.isFinite(message.created_at) && message.created_at > 0) {
      const timestamp = message.created_at * 1000;
      for (let index = firstItem; index < items.length; index++)
        items[index] = {
          ...(items[index] as StreamItem),
          startedAt: timestamp,
          endedAt: timestamp,
        };
    }
  }
  return items;
}

function identity(item: StreamItem): string {
  const scope = [item.turnId, item.kind];
  if (item.kind === "plan") return JSON.stringify([...scope, item.plan.name, item.plan.steps]);
  if (item.kind === "tool")
    return JSON.stringify([
      ...scope,
      item.phase ?? (item.result !== undefined ? "result" : "call"),
      item.toolCallId || item.id,
    ]);
  if (item.kind === "artifact") return JSON.stringify([item.kind, item.artifact.id]);
  if (item.kind === "reasoning")
    return JSON.stringify([
      ...scope,
      item.source,
      item.callAnchor ? ["call", item.callAnchor] : ["text", item.text],
    ]);
  if (item.kind === "user") return JSON.stringify([...scope, !!item.feedback, item.text]);
  if ("text" in item) return JSON.stringify([...scope, item.text]);
  return JSON.stringify([...scope, item.id]);
}

// A partial recovery may omit the plan tool history and its event replay.
// Keep confirmed completion records at the nearest surviving transcript boundary.
export function restoreCompletedPlans(
  previous: StreamItem[],
  restored: StreamItem[],
): StreamItem[] {
  const items = [...restored];
  const remaining = new Map<string, number>();
  for (const item of restored) {
    if (item.kind !== "plan") continue;
    const key = identity(item);
    remaining.set(key, (remaining.get(key) ?? 0) + 1);
  }
  for (const [index, item] of previous.entries()) {
    if (item.kind !== "plan") continue;
    const key = identity(item);
    const count = remaining.get(key) ?? 0;
    if (count) {
      remaining.set(key, count - 1);
      continue;
    }
    const following = previous
      .slice(index + 1)
      .find((entry) => items.some((row) => identity(row) === identity(entry)));
    if (following) {
      items.splice(
        items.findIndex((row) => identity(row) === identity(following)),
        0,
        item,
      );
      continue;
    }
    const preceding = previous
      .slice(0, index)
      .reverse()
      .find((entry) => items.some((row) => identity(row) === identity(entry)));
    const position = preceding
      ? items.map(identity).lastIndexOf(identity(preceding)) + 1
      : items.length;
    items.splice(position, 0, item);
  }
  return items;
}

function overlayItem(stored: StreamItem, live: StreamItem): StreamItem {
  if (stored.kind === "artifact" && live.kind === "artifact")
    return {
      ...live,
      toolCallId: stored.toolCallId ?? live.toolCallId,
      tool: stored.tool ?? live.tool,
      resultId: stored.resultId ?? live.resultId,
    };
  if (
    stored.kind === "reasoning" &&
    live.kind === "reasoning" &&
    stored.callAnchor &&
    stored.callAnchor === live.callAnchor
  )
    return { ...live, text: stored.text };
  if (stored.kind === "final" && live.kind === "final")
    return {
      ...live,
      feedbackId: stored.feedbackId ?? live.feedbackId,
      feedbackRating: stored.feedbackId ? stored.feedbackRating : live.feedbackRating,
    };
  if (stored.kind === "user" && live.kind === "user")
    return {
      ...live,
      questions: stored.questions ?? live.questions,
      delivery: "delivered",
      feedback: stored.feedback,
    };
  return live;
}

function overlay(stored: StreamItem, live: StreamItem): StreamItem {
  const item = overlayItem(stored, live);
  // A replay may arrive long after execution. Persisted timestamps describe the
  // original work, whereas live timestamps describe receipt in this browser.
  const startedAt = stored.startedAt ?? live.startedAt;
  const endedAt = stored.endedAt ?? live.endedAt;
  if (startedAt === undefined && endedAt === undefined) return item;
  return { ...item, startedAt, endedAt };
}

// Live rows retain server delivery order. History only fills missing rows at
// shared record boundaries; turn IDs never form groups or sorting keys.
export function mergeTranscript(messages: SessionMessage[], live: StreamItem[]): StreamItem[] {
  return mergeTranscriptItems(historyItems(messages), live);
}

export function mergeTranscriptItems(stored: StreamItem[], live: StreamItem[]): StreamItem[] {
  if (!stored.length) return live;
  if (!live.length) return stored;
  const matched = new Map<number, number>();
  const used = new Set<number>();
  const byIdentity = new Map<string, number[]>();
  const byId = new Map<string, number>();
  stored.forEach((item, index) => {
    byId.set(item.id, index);
    const key = identity(item);
    const indices = byIdentity.get(key) ?? [];
    indices.push(index);
    byIdentity.set(key, indices);
  });
  const result = live.map((item, position) => {
    const exact = byId.get(item.id);
    const candidates = byIdentity.get(identity(item)) ?? [];
    while (candidates.length && used.has(candidates[0] as number)) candidates.shift();
    const index = exact !== undefined && !used.has(exact) ? exact : candidates.shift();
    if (index === undefined) return item;
    used.add(index);
    matched.set(index, position);
    return overlay(stored[index] as StreamItem, item);
  });
  const before = new Map<number, StreamItem[]>();
  const boundaries = new Map(matched);
  // A primary prompt and all earlier history precede that request's first
  // emitted event, including partial replay rows with no persisted counterpart.
  stored.forEach((item, index) => {
    if (item.kind !== "user" || item.feedback || matched.has(index)) return;
    const firstEvent = live.findIndex((entry) => entry.turnId === item.turnId);
    if (firstEvent >= 0) boundaries.set(index, firstEvent);
  });
  let next: number | undefined;
  const following = new Map<number, number>();
  for (let index = stored.length - 1; index >= 0; index--) {
    const position = boundaries.get(index);
    if (position !== undefined) next = position;
    if (next !== undefined) following.set(index, next);
  }
  let previous: number | undefined;
  stored.forEach((item, index) => {
    const position = matched.get(index);
    if (position !== undefined) {
      previous = position;
      return;
    }
    const boundary = following.get(index) ?? (previous === undefined ? 0 : previous + 1);
    const rows = before.get(boundary) ?? [];
    rows.push(item);
    before.set(boundary, rows);
  });
  return result
    .flatMap((item, index) => [...(before.get(index) ?? []), item])
    .concat(before.get(result.length) ?? []);
}
