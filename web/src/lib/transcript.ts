import type { SessionMessage } from "@/types/api";
import { agentMailItems } from "./agent-mail";
import { fileMessageDisplay } from "./message-files";
import type { StreamItem } from "./stream-reducer";
import { asRecord, parseJson, toolFailed } from "./tool-output";

export function historyItems(messages: SessionMessage[]): StreamItem[] {
  const items: StreamItem[] = [];
  for (const message of [...messages].sort(
    (a, b) => Number(a.sequence_no ?? a.id) - Number(b.sequence_no ?? b.id),
  )) {
    const turnId = message.turn_id ?? "";
    const id = `history-${message.sequence_no ?? message.id}`;
    const payload = asRecord(message.payload_json);
    if (message.role === "user" && payload.source === "agent_mail") {
      items.push(...agentMailItems(message.content, turnId, id));
    } else if (message.role === "user") {
      items.push({
        kind: "user",
        id,
        turnId,
        text: fileMessageDisplay(message.content),
        delivery: "delivered",
        feedback: payload.source === "user",
      });
    } else if (message.kind === "assistant_tool_calls") {
      const text = [payload.reasoning_content, message.content]
        .filter((part) => typeof part === "string" && part)
        .join("\n\n");
      if (text)
        items.push({
          kind: "reasoning",
          id: `${id}-reasoning`,
          turnId,
          text,
          source: "reasoning",
          open: false,
        });
      for (const call of Array.isArray(payload.calls) ? payload.calls : []) {
        const entry = asRecord(call);
        const callId = String(entry.tool_call_id ?? "");
        items.push({
          kind: "tool",
          id: `${id}-${callId}`,
          turnId,
          tool: String(entry.name ?? "Tool"),
          toolCallId: callId,
          args: parseJson(entry.arguments ?? entry.input),
          status: "stopped",
        });
      }
    } else if (message.role === "tool") {
      const result = parseJson(message.content);
      const index = items.findIndex(
        (item) =>
          item.kind === "tool" &&
          item.turnId === turnId &&
          !!message.tool_call_id &&
          item.toolCallId === message.tool_call_id,
      );
      const status = toolFailed(result) ? "error" : "done";
      const existing = items[index];
      if (existing?.kind === "tool") items[index] = { ...existing, result, status };
      else
        items.push({
          kind: "tool",
          id,
          turnId,
          tool: message.tool_name ?? "Tool",
          toolCallId: message.tool_call_id ?? "",
          args: {},
          result,
          status,
        });
    } else if (message.role === "assistant" && message.content) {
      items.push({
        kind: "final",
        id,
        turnId,
        text: message.content,
        feedbackId: message.feedback_id,
        feedbackRating: message.feedback_rating,
      });
    } else if (message.role === "system" && message.content) {
      items.push({ kind: "reflection", id, turnId, text: message.content });
    }
    for (const artifact of message.artifacts ?? []) {
      items.push({ kind: "artifact", id: artifact.id, turnId: artifact.turn_id, artifact });
    }
  }
  return items;
}

// History is authoritative. Overlay live updates by identity rather than hiding
// a whole turn, which would drop earlier tool results after a reconnect.
export function mergeTranscript(messages: SessionMessage[], live: StreamItem[]): StreamItem[] {
  const stored = historyItems(messages);
  const turns = new Map<string, StreamItem[]>();
  const keyOf = (item: StreamItem) => item.turnId ?? item.id;
  const order = [...new Set(stored.map(keyOf))];
  const liveOrder = [...new Set(live.map(keyOf))];
  for (let index = 0; index < liveOrder.length; index++) {
    const key = liveOrder[index] as string;
    if (order.includes(key)) continue;
    // A recent history page may omit whole earlier turns. Keep them before
    // the next shared turn instead of appending old answers after new ones.
    const anchor = liveOrder.slice(index + 1).find((next) => order.includes(next));
    order.splice(anchor === undefined ? order.length : order.indexOf(anchor), 0, key);
  }
  for (const item of [...stored, ...live]) {
    const key = keyOf(item);
    if (!turns.has(key)) turns.set(key, []);
  }
  for (const [turnId] of turns) {
    const baseline = stored.filter((item) => (item.turnId ?? item.id) === turnId);
    const updates = live.filter((item) => (item.turnId ?? item.id) === turnId);
    const used = new Set<string>();
    const matches = (item: StreamItem, other: StreamItem) =>
      (item.kind === "user" &&
        other.kind === "user" &&
        item.text === other.text &&
        (!item.feedback || other.feedback)) ||
      (item.kind === "agent_message" &&
        other.kind === "agent_message" &&
        item.text === other.text) ||
      (item.kind === "tool" &&
        other.kind === "tool" &&
        !!item.toolCallId &&
        item.toolCallId === other.toolCallId) ||
      (item.kind === "final" && other.kind === "final" && item.text === other.text) ||
      item.id === other.id;
    const replacedReasoning = new Set<string>();
    for (let position = 0; position < updates.length; position++) {
      if (updates[position]?.kind !== "reasoning") continue;
      const next = updates
        .slice(position + 1)
        .find((item) => item.kind !== "reasoning" && item.kind !== "artifact");
      if (!next || (next.kind !== "tool" && next.kind !== "final")) continue;
      const anchor = baseline.findIndex((item) => matches(next, item));
      for (let index = anchor - 1; index >= 0; index--) {
        const item = baseline[index];
        if (item?.kind !== "reasoning") break;
        replacedReasoning.add(item.id);
      }
    }
    const result = baseline.filter((item) => !replacedReasoning.has(item.id));
    for (let position = 0; position < updates.length; position++) {
      const item = updates[position] as StreamItem;
      const index = result.findIndex((other) => !used.has(other.id) && matches(item, other));
      if (index < 0) {
        // Insert transient reasoning before the next known call/final, keeping
        // the process ahead of the answer when persisted history catches up.
        const anchor = updates
          .slice(position + 1)
          .map((next) => result.findIndex((other) => !used.has(other.id) && matches(next, other)))
          .find((index) => index >= 0);
        result.splice(anchor ?? result.length, 0, item);
      } else {
        const other = result[index];
        if (other) used.add(other.id);
        result[index] =
          item.kind === "user" && other?.kind === "user"
            ? { ...item, feedback: item.feedback ?? other.feedback, delivery: "delivered" }
            : item.kind === "tool" && other?.kind === "tool"
              ? {
                  ...item,
                  result: item.result ?? other.result,
                  status:
                    other.result !== undefined && item.result === undefined
                      ? other.status
                      : item.status,
                }
              : item.kind === "final" && other?.kind === "final" && other.feedbackId
                ? { ...item, feedbackId: other.feedbackId, feedbackRating: other.feedbackRating }
                : item;
      }
      used.add(item.id);
    }
    turns.set(turnId, result);
  }
  return order.flatMap((key) => turns.get(key) ?? []);
}
