import { msg } from "@/i18n";
import type { CanvasQuestion } from "@/lib/canvas-question";
import type {
  ArtifactData,
  AskUserData,
  OperationApprovalData,
  ResponseRating,
  SessionMessage,
  ToolApprovalData,
} from "@/types/api";
import type {
  ApprovalEventData,
  AskUserEventData,
  OperationApprovalEventData,
  SessionEvent,
  TextEventData,
  ToolCallEventData,
  ToolResultEventData,
  ToolStreamEventData,
  TurnEndEventData,
  TurnStartEventData,
} from "@/types/events";
import { type AgentMailItem, agentMailItems } from "./agent-mail";
import { interactionLabel } from "./interactions";
import {
  type CompletedPlanItem,
  completedPlanItems,
  type PlanState,
  parsePlanState,
  planStateAfterResult,
  plansFromTranscript,
} from "./plan-state";
import { asRecord, toolFailed } from "./tool-output";
import { mergeTranscript, restoreCompletedPlans } from "./transcript";

export type StreamPhase = "idle" | "thinking" | "working" | "waiting" | "done";
export type ConnectionState = "connecting" | "live" | "reconnecting" | "offline";

export type StreamItem = (
  | AgentMailItem
  | CompletedPlanItem
  | {
      kind: "user";
      questions?: CanvasQuestion[];
      assignmentDetails?: string;
      id: string;
      text: string;
      turnId: string | null;
      feedback?: boolean;
      delivery?: "sending" | "queued" | "delivered" | "unconfirmed";
    }
  | {
      kind: "reasoning";
      id: string;
      turnId: string;
      text: string;
      source: "thought" | "reasoning";
      callAnchor?: string;
      open: boolean;
    }
  | {
      kind: "tool";
      phase?: "call" | "stream" | "result";
      id: string;
      turnId: string;
      tool: string;
      toolCallId: string;
      args: unknown;
      result?: unknown;
      stream?: string;
      streamKind?: string;
      queue?: string;
      status: "running" | "done" | "error" | "stopped";
    }
  | {
      kind: "final";
      id: string;
      turnId: string;
      text: string;
      feedbackId?: string;
      feedbackRating?: ResponseRating;
    }
  | { kind: "reflection"; id: string; turnId: string; text: string }
  | { kind: "error"; id: string; turnId: string | null; message: string; stopped?: boolean }
  | { kind: "interaction"; id: string; turnId: string; label: string }
  | {
      kind: "artifact";
      id: string;
      turnId: string;
      artifact: ArtifactData;
      toolCallId?: string;
      tool?: string;
      resultId?: string;
    }
) & { eventKey?: string; startedAt?: number; endedAt?: number };

export type PendingInteraction =
  | {
      kind: "ask_user";
      id: string;
      turnId: string;
      receivedAt: number;
      data: AskUserData;
    }
  | {
      kind: "approval";
      id: string;
      turnId: string;
      receivedAt: number;
      variant: "tool";
      message: string;
      data: ToolApprovalData;
    }
  | {
      kind: "approval";
      id: string;
      turnId: string;
      receivedAt: number;
      variant: "operation";
      message: string;
      data: OperationApprovalData;
    };

export interface StreamState {
  canvasHasContent?: boolean;
  agentsVersion: number;
  jobsVersion: number;
  plan: PlanState | null;
  connection: ConnectionState;
  phase: StreamPhase;
  turnId: string | null;
  queuePosition: number | null;
  items: StreamItem[];
  pending: PendingInteraction[];
  lastEventId: number;
  seenEvents: string[];
}

export type StreamAction =
  | { type: "reset" }
  | { type: "connection"; connection: ConnectionState }
  | { type: "event"; eventId: number; event: SessionEvent; receivedAt?: number | null }
  | {
      type: "user";
      questions?: CanvasQuestion[];
      text: string;
      id?: string;
      turnId?: string | null;
    }
  | { type: "accepted"; id: string; turnId: string; feedback: boolean; finished?: boolean }
  | { type: "remove_user"; id: string }
  | { type: "send_error"; message: string }
  | { type: "resolve"; id: string };

let sequence = 0;
function nextId(prefix: string): string {
  sequence += 1;
  return `${prefix}-${Date.now()}-${sequence}`;
}

export function createInitialStreamState(): StreamState {
  return {
    agentsVersion: 0,
    jobsVersion: 0,
    plan: null,
    connection: "connecting",
    phase: "idle",
    turnId: null,
    queuePosition: null,
    items: [],
    pending: [],
    lastEventId: 0,
    seenEvents: [],
  };
}

function closeReasoning(items: StreamItem[]): StreamItem[] {
  let changed = false;
  const next = items.map((item) => {
    if (item.kind === "reasoning" && item.open) {
      changed = true;
      return { ...item, open: false };
    }
    return item;
  });
  return changed ? next : items;
}

function appendReasoning(
  items: StreamItem[],
  turnId: string,
  text: string,
  source: "thought" | "reasoning",
): StreamItem[] {
  if (!text) return items;
  const last = items.at(-1);
  if (last?.kind === "reasoning" && last.turnId === turnId && last.open && last.source === source) {
    return [...items.slice(0, -1), { ...last, text: last.text + text }];
  }
  return [
    ...closeReasoning(items),
    { kind: "reasoning", id: nextId("reasoning"), turnId, text, source, open: true },
  ];
}

function applyToolCall(items: StreamItem[], data: ToolCallEventData): StreamItem[] {
  const next = [...closeReasoning(items)];
  const preceding: number[] = [];
  const sources = new Map<string, number>();
  for (let index = next.length - 1; index >= 0; index--) {
    const item = next[index];
    if (item?.kind !== "reasoning" || item.turnId !== data.turn_id || item.callAnchor) break;
    preceding.push(index);
    sources.set(item.source, (sources.get(item.source) ?? 0) + 1);
  }
  if (data.tool_call_id)
    for (const index of preceding) {
      const item = next[index];
      if (item?.kind === "reasoning" && sources.get(item.source) === 1)
        next[index] = { ...item, callAnchor: data.tool_call_id };
    }
  return [
    ...next,
    {
      kind: "tool",
      phase: "call",
      id: nextId("tool-call"),
      turnId: data.turn_id,
      tool: data.tool,
      toolCallId: data.tool_call_id ?? "",
      args: data.args,
      status: "running",
    },
  ];
}

function applyToolStream(items: StreamItem[], data: ToolStreamEventData): StreamItem[] {
  const next = closeReasoning(items);
  const last = next.at(-1);
  if (
    last?.kind === "tool" &&
    last.phase === "stream" &&
    last.turnId === data.turn_id &&
    last.toolCallId === (data.tool_call_id ?? "") &&
    last.tool === data.tool &&
    last.streamKind === data.kind
  ) {
    return [...next.slice(0, -1), { ...last, stream: `${last.stream ?? ""}${data.text}` }];
  }
  return [
    ...next,
    {
      kind: "tool",
      phase: "stream",
      id: nextId("tool-stream"),
      turnId: data.turn_id,
      tool: data.tool,
      toolCallId: data.tool_call_id ?? "",
      args: {},
      stream: data.text,
      streamKind: data.kind,
      status: "running",
    },
  ];
}

function applyToolResult(items: StreamItem[], data: ToolResultEventData): StreamItem[] {
  const result = data.result ?? data;
  return [
    ...closeReasoning(items),
    {
      kind: "tool",
      phase: "result",
      id: nextId("tool-result"),
      turnId: data.turn_id,
      tool: data.tool,
      toolCallId: data.tool_call_id ?? "",
      args: {},
      result,
      status: toolFailed(result) || toolFailed(data) ? "error" : "done",
    },
  ];
}

function applyAskUser(state: StreamState, data: AskUserEventData): StreamState {
  const requestId = data.data?.request_id;
  if (!requestId) return state;
  if (state.pending.some((item) => item.id === requestId)) return state;
  return {
    ...state,
    phase: "waiting",
    items: [
      ...closeReasoning(state.items),
      { kind: "interaction", id: requestId, turnId: data.turn_id, label: data.data.question },
    ],
    pending: [
      ...state.pending,
      {
        kind: "ask_user",
        id: requestId,
        turnId: data.turn_id,
        receivedAt: Date.now(),
        data: data.data,
      },
    ],
  };
}

function applyApproval(state: StreamState, data: ApprovalEventData): StreamState {
  const id = data.data.request_id ?? `${data.turn_id}:approval:${data.data.tool}`;
  if (state.pending.some((item) => item.id === id)) return state;
  const message = interactionLabel(data.message || msg("common.toolApprovalRequested"));
  return {
    ...state,
    phase: "waiting",
    items: [
      ...closeReasoning(state.items),
      { kind: "interaction", id, turnId: data.turn_id, label: message },
    ],
    pending: [
      ...state.pending,
      {
        kind: "approval",
        id,
        turnId: data.turn_id,
        receivedAt: Date.now(),
        variant: "tool",
        message,
        data: data.data,
      },
    ],
  };
}

function applyOperationApproval(state: StreamState, data: OperationApprovalEventData): StreamState {
  const id =
    data.data.request_id ??
    `${data.turn_id}:operation:${data.data.tool}:${data.data.action}:${data.data.target}`;
  if (state.pending.some((item) => item.id === id)) return state;
  const message = interactionLabel(data.message || msg("common.operationApprovalRequested"));
  return {
    ...state,
    phase: "waiting",
    items: [
      ...closeReasoning(state.items),
      { kind: "interaction", id, turnId: data.turn_id, label: message },
    ],
    pending: [
      ...state.pending,
      {
        kind: "approval",
        id,
        turnId: data.turn_id,
        receivedAt: Date.now(),
        variant: "operation",
        message,
        data: data.data,
      },
    ],
  };
}

interface RuntimeSnapshot {
  canvas_has_content?: boolean;
  turn_id: string;
  status: string;
  final_text?: string;
  stream_text?: string;
  history?: { items: SessionMessage[] };
  events?: { name: string; agent_id?: string; turn_id: string; sequence?: number; data: unknown }[];
  pending_interactions?: {
    interaction_id: string;
    kind: string;
    request: AskUserData & ToolApprovalData & OperationApprovalData & { tool_name?: string };
  }[];
}

function restoreSnapshot(state: StreamState, snapshot: RuntimeSnapshot): StreamState {
  let next: StreamState = {
    ...createInitialStreamState(),
    canvasHasContent:
      typeof snapshot.canvas_has_content === "boolean" ? snapshot.canvas_has_content : undefined,
    connection: state.connection,
    lastEventId: state.lastEventId,
  };
  const active = ["queued", "running", "waiting", "cancelling"].includes(snapshot.status);
  next.turnId = active ? snapshot.turn_id : null;
  next.phase = active ? "working" : "idle";
  const types: Record<string, string> = {
    "tool.call": "tool_call",
    "tool.result": "tool_result",
    "tool.failed": "tool_result",
    "tool.stream.delta": "tool_stream",
    "react.reasoning.delta": "reasoning",
    "react.content.delta": "thought",
    "react.thought.delta": "thought",
    "react.final.delta": "thought",
    "react.final": "final",
    "react.reflection": "reflection",
    "react.user.steer": "runtime_event",
    "react.agent.mail": "runtime_event",
    "plan.updated": "runtime_event",
    "process.started": "runtime_event",
    "process.completed": "runtime_event",
  };
  for (const event of snapshot.events ?? []) {
    const agent = event.agent_id || asRecord(event.data).agent_id;
    if (agent && agent !== "/root") continue;
    const type = types[event.name];
    if (!type) continue;
    const data = {
      ...asRecord(event.data),
      turn_id: event.turn_id,
      sequence: event.sequence,
      ...(type === "runtime_event" ? { event } : {}),
    };
    next = applyEvent(next, { id: 0, type, data }, null);
  }
  if (active && snapshot.stream_text) {
    const last = next.items.at(-1);
    if (
      last?.kind === "reasoning" &&
      last.source === "thought" &&
      last.open &&
      last.turnId === snapshot.turn_id
    ) {
      next.items = [...next.items.slice(0, -1), { ...last, text: snapshot.stream_text }];
    } else
      next.items = appendReasoning(next.items, snapshot.turn_id, snapshot.stream_text, "thought");
  }
  if (
    !active &&
    snapshot.final_text &&
    !next.items.some(
      (item) =>
        item.kind === "final" &&
        item.turnId === snapshot.turn_id &&
        item.text === snapshot.final_text,
    )
  ) {
    next.items.push({
      kind: "final",
      id: `snapshot-${snapshot.turn_id}`,
      turnId: snapshot.turn_id,
      text: snapshot.final_text,
    });
  }
  if (["interrupted", "cancelled", "failed"].includes(snapshot.status)) {
    const stopped = snapshot.status !== "failed";
    next.items.push({
      kind: "error",
      id: `snapshot-status-${snapshot.turn_id}`,
      turnId: snapshot.turn_id,
      stopped,
      message: stopped
        ? msg("common.stoppedCompletedActionsAreKept")
        : msg("common.thisTurnFailed"),
    });
  }
  for (const interaction of snapshot.pending_interactions ?? []) {
    const data = {
      ...interaction.request,
      request_id: interaction.interaction_id,
      tool: interaction.request.tool ?? interaction.request.tool_name ?? "",
    };
    const event = { turn_id: snapshot.turn_id, message: interaction.kind, data };
    if (interaction.kind === "ask_user") next = applyAskUser(next, event);
    else if (interaction.kind === "tool_approval") next = applyApproval(next, event);
    else if (interaction.kind === "operation_approval") next = applyOperationApproval(next, event);
  }
  next.items = mergeTranscript(snapshot.history?.items ?? [], next.items);
  next.items = restoreCompletedPlans(state.items, next.items);
  next.plan = next.plan ?? plansFromTranscript(next.items) ?? state.plan;
  next.jobsVersion = state.jobsVersion + 1;
  next.agentsVersion = state.agentsVersion + 1;
  const restoredCounts = new Map<string, number>();
  const observedCounts = new Map<string, number>();
  const userKey = (turnId: string | null, text: string) => JSON.stringify([turnId, text]);
  for (const item of next.items) {
    if (item.kind !== "user") continue;
    const key = userKey(item.turnId, item.text);
    restoredCounts.set(key, (restoredCounts.get(key) ?? 0) + 1);
  }
  for (const item of state.items) {
    if (item.kind !== "user") continue;
    const key = userKey(item.turnId ?? (active ? snapshot.turn_id : null), item.text);
    const occurrence = (observedCounts.get(key) ?? 0) + 1;
    observedCounts.set(key, occurrence);
    if (!item.delivery || item.delivery === "delivered") continue;
    if (occurrence <= (restoredCounts.get(key) ?? 0)) continue;
    next.items.push({
      ...item,
      delivery: active && item.turnId === snapshot.turn_id ? item.delivery : "unconfirmed",
    });
  }
  if (!active)
    next.items = closeReasoning(next.items).map((item) =>
      item.kind === "tool" && item.status === "running" ? { ...item, status: "stopped" } : item,
    );
  if (next.pending.length === 0) next.phase = active ? "working" : "idle";
  return next;
}

function applyEvent(
  state: StreamState,
  event: SessionEvent,
  receivedAt: number | null = Date.now(),
): StreamState {
  const data = asRecord(event.data);
  // One runtime completion projects to both error and turn_end SSE events.
  // Deduplicate each projection so the error cannot swallow lifecycle cleanup.
  const eventKey =
    typeof data.sequence === "number" && data.sequence > 0
      ? `runtime:${data.sequence}:${event.type}`
      : event.id > 0
        ? `sse:${event.id}`
        : undefined;
  if (event.type !== "snapshot" && eventKey && state.seenEvents.includes(eventKey)) return state;
  let next = applyEventData(state, event);
  // Replay has no receipt time: recover recorded history timestamps instead of
  // presenting the speed of replay as the duration of the original execution.
  if (receivedAt !== null && event.type !== "snapshot" && next.items !== state.items) {
    const previous = new Map(state.items.map((item) => [item.id, item]));
    next = {
      ...next,
      items: next.items.map((item) =>
        item === previous.get(item.id)
          ? item
          : {
              ...item,
              startedAt: item.startedAt ?? receivedAt,
              endedAt: Math.max(item.endedAt ?? receivedAt, receivedAt),
            },
      ),
    };
  }
  if (!eventKey || event.type === "snapshot") return next;
  const seenEvents = [...next.seenEvents, eventKey].slice(-4096);
  // Keep replay bookkeeping without invalidating the transcript for status-only events.
  if (next.items === state.items) return { ...next, seenEvents };
  const existing = new Map(state.items.map((item) => [item.id, item.kind]));
  return {
    ...next,
    seenEvents,
    items: next.items.map((item) =>
      existing.get(item.id) === item.kind ? item : { ...item, eventKey },
    ),
  };
}

function applyEventData(state: StreamState, event: SessionEvent): StreamState {
  switch (event.type) {
    case "snapshot":
      return restoreSnapshot(state, event.data as RuntimeSnapshot);
    case "canvas.updated": {
      const hasContent = asRecord(event.data).canvas_has_content;
      return typeof hasContent === "boolean" ? { ...state, canvasHasContent: hasContent } : state;
    }
    case "ready": {
      const ready = event.data as { resume_from?: number };
      return {
        ...state,
        connection: "live",
        lastEventId: Math.max(state.lastEventId, ready.resume_from ?? 0),
      };
    }
    case "turn_start": {
      const data = event.data as TurnStartEventData;
      const turnId = data.turn_id || state.turnId;
      const items = state.items.map((item, index) =>
        index === state.items.length - 1 && item.kind === "user" && !item.turnId
          ? { ...item, turnId }
          : item,
      );
      return {
        ...state,
        turnId,
        phase: "working",
        queuePosition: data.queue_position ?? null,
        items,
      };
    }
    case "thought":
    case "reasoning": {
      const data = event.data as TextEventData;
      const source = event.type === "thought" ? "thought" : "reasoning";
      return {
        ...state,
        phase: state.phase === "waiting" ? "waiting" : "thinking",
        items: appendReasoning(state.items, data.turn_id, data.text ?? "", source),
      };
    }
    case "tool_call":
      return {
        ...state,
        phase: "working",
        items: applyToolCall(state.items, event.data as ToolCallEventData),
      };
    case "tool_stream":
      return {
        ...state,
        phase: "working",
        items: applyToolStream(state.items, event.data as ToolStreamEventData),
      };
    case "tool_result": {
      const items = applyToolResult(state.items, event.data as ToolResultEventData);
      const result = items.at(-1);
      const plan =
        result?.kind === "tool" ? planStateAfterResult(result, items, state.plan) : state.plan;
      return {
        ...state,
        phase: state.phase === "waiting" ? "waiting" : "working",
        items:
          result?.kind === "tool"
            ? [...items, ...completedPlanItems(state.plan, plan, result)]
            : items,
        plan,
      };
    }
    case "reflection": {
      const data = event.data as TextEventData;
      return {
        ...state,
        items: [
          ...closeReasoning(state.items),
          { kind: "reflection", id: nextId("reflection"), turnId: data.turn_id, text: data.text },
        ],
      };
    }
    case "final": {
      const data = event.data as TextEventData;
      const last = state.items.at(-1);
      const preview =
        last?.kind === "reasoning" &&
        last.source === "thought" &&
        last.open &&
        !last.callAnchor &&
        last.turnId === data.turn_id
          ? last
          : undefined;
      const items = preview ? state.items.slice(0, -1) : state.items;
      return {
        ...state,
        phase: "done",
        items: [
          ...closeReasoning(items),
          {
            kind: "final",
            id: preview?.id ?? nextId("final"),
            turnId: data.turn_id,
            text: data.text,
            startedAt: preview?.startedAt,
          },
        ],
      };
    }
    case "turn_end": {
      const data = event.data as TurnEndEventData;
      return {
        ...state,
        phase: state.turnId && state.turnId !== data.turn_id ? state.phase : "idle",
        turnId: state.turnId && state.turnId !== data.turn_id ? state.turnId : null,
        queuePosition: state.turnId && state.turnId !== data.turn_id ? state.queuePosition : null,
        items: state.items.map((item) =>
          item.kind === "reasoning" && item.turnId === data.turn_id
            ? { ...item, open: false }
            : item.kind === "tool" && item.turnId === data.turn_id && item.status === "running"
              ? { ...item, status: "stopped" }
              : item.kind === "user" && item.turnId === data.turn_id && item.delivery === "queued"
                ? { ...item, delivery: "unconfirmed" }
                : item,
        ),
        pending: state.pending.filter((item) => item.turnId !== data.turn_id),
      };
    }
    case "runtime_event": {
      const data = event.data as {
        turn_id: string;
        agent_id?: string;
        event?: { name?: string; data?: { text?: string; display_text?: string } };
      };
      if (["agent.started", "agent.updated", "agent.completed"].includes(data.event?.name ?? ""))
        return { ...state, agentsVersion: state.agentsVersion + 1 };
      if (data.agent_id && data.agent_id !== "/root") return state;
      if (data.event?.name === "tool.queued" || data.event?.name === "tool.admitted") {
        const details = data.event.data as { tool_call_id?: string; text?: string } | undefined;
        if (!details?.tool_call_id) return state;
        const queue = data.event.name === "tool.queued" ? details.text : undefined;
        return {
          ...state,
          items: state.items.map((item) =>
            item.kind === "tool" &&
            item.turnId === data.turn_id &&
            item.toolCallId === details.tool_call_id
              ? { ...item, queue }
              : item,
          ),
        };
      }
      if (data.event?.name === "process.started" || data.event?.name === "process.completed")
        return { ...state, jobsVersion: state.jobsVersion + 1 };
      if (data.event?.name === "plan.updated") {
        const plan = parsePlanState(data.event.data) ?? state.plan;
        const completed = completedPlanItems(state.plan, plan, {
          id: nextId("plan"),
          turnId: data.turn_id,
        });
        return {
          ...state,
          plan,
          items: completed.length ? [...closeReasoning(state.items), ...completed] : state.items,
        };
      }
      if (data.event?.name === "react.agent.mail") {
        return {
          ...state,
          items: [
            ...closeReasoning(state.items),
            ...agentMailItems(data.event.data?.text ?? "", data.turn_id, nextId("agent-mail")),
          ],
        };
      }
      if (data.event?.name !== "react.user.steer") return state;
      const text = data.event.data?.display_text ?? data.event.data?.text ?? "";
      const index = state.items.findIndex(
        (item) =>
          item.kind === "user" &&
          item.feedback &&
          item.turnId === data.turn_id &&
          item.text === text &&
          item.delivery !== "delivered",
      );
      const items = [...closeReasoning(state.items)];
      if (index >= 0) {
        const [item] = items.splice(index, 1);
        if (item?.kind === "user") items.push({ ...item, delivery: "delivered" });
      } else
        items.push({
          kind: "user",
          id: nextId("steer"),
          turnId: data.turn_id,
          text,
          delivery: "delivered",
          feedback: true,
        });
      return { ...state, items };
    }
    case "artifact_ready": {
      const artifact = event.data as ArtifactData;
      return {
        ...state,
        items: [
          ...closeReasoning(state.items),
          {
            kind: "artifact",
            id: nextId("artifact"),
            turnId: artifact.turn_id,
            artifact,
            toolCallId: artifact.generation?.tool_call_id,
            tool: artifact.generation?.tool,
          },
        ],
      };
    }
    case "error": {
      const data = event.data as { turn_id?: string; message?: string; status?: string };
      const stopped = data.status === "interrupted" || data.status === "cancelled";
      return {
        ...state,
        phase: "idle",
        items: [
          ...state.items,
          {
            kind: "error",
            id: nextId("error"),
            turnId: data.turn_id ?? null,
            message: stopped
              ? msg("common.stoppedCompletedActionsAreKept")
              : (data.message ?? msg("common.turnFailed")),
            stopped,
          },
        ],
      };
    }
    case "ask_user":
      return applyAskUser(state, event.data as AskUserEventData);
    case "approval_required":
      return applyApproval(state, event.data as ApprovalEventData);
    case "operation_approval_required":
      return applyOperationApproval(state, event.data as OperationApprovalEventData);
    case "interaction.resolved": {
      const data = event.data as { request_id?: string; turn_id?: string };
      const pending = state.pending.filter((item) => {
        if (data.request_id) return item.id !== data.request_id;
        if (data.turn_id) return item.turnId !== data.turn_id;
        return false;
      });
      return {
        ...state,
        pending,
        phase: pending.length > 0 ? "waiting" : state.phase === "waiting" ? "working" : state.phase,
      };
    }
    default:
      return state;
  }
}

export function streamReducer(state: StreamState, action: StreamAction): StreamState {
  switch (action.type) {
    case "reset":
      return createInitialStreamState();
    case "connection":
      return { ...state, connection: action.connection };
    case "event":
      return applyEvent(
        { ...state, lastEventId: Math.max(state.lastEventId, action.eventId) },
        action.event,
        action.receivedAt,
      );
    case "user":
      return {
        ...state,
        phase: state.phase === "waiting" ? "waiting" : "working",
        items: [
          ...state.items,
          {
            kind: "user",
            id: action.id ?? nextId("user"),
            questions: action.questions,
            text: action.text,
            turnId: action.turnId ?? null,
            delivery: "sending",
            feedback: !!action.turnId,
            startedAt: Date.now(),
          },
        ],
      };
    case "accepted":
      return {
        ...state,
        items: state.items.map((item) =>
          item.id === action.id && item.kind === "user"
            ? {
                ...item,
                turnId: action.turnId,
                delivery:
                  item.delivery === "delivered"
                    ? "delivered"
                    : action.finished
                      ? "unconfirmed"
                      : action.feedback
                        ? "queued"
                        : "delivered",
              }
            : item,
        ),
      };
    case "remove_user":
      return {
        ...state,
        phase: state.turnId ? state.phase : "idle",
        items: state.items.filter((item) => item.id !== action.id),
      };
    case "send_error":
      return {
        ...state,
        phase: "idle",
        items: [
          ...state.items,
          { kind: "error", id: nextId("error"), turnId: null, message: action.message },
        ],
      };
    case "resolve":
      return { ...state, pending: state.pending.filter((item) => item.id !== action.id) };
    default:
      return state;
  }
}
