import { msg } from "@/i18n";
import type { AgentRuntimeEvent } from "@/types/agents";
import { api, errorMessage } from "./api";
import {
  createInitialStreamState,
  type StreamItem,
  type StreamState,
  streamReducer,
} from "./stream-reducer";
import { asRecord } from "./tool-output";

function sequence(event: AgentRuntimeEvent): number {
  const value = event.data.agent_event_sequence;
  return typeof value === "number" && Number.isSafeInteger(value) && value > 0 ? value : 0;
}

export function readAgentEvent(value: unknown): AgentRuntimeEvent | null {
  const event = asRecord(value);
  return typeof event.name === "string"
    ? { ...event, name: event.name, data: asRecord(event.data) }
    : null;
}

function rowKey(item: StreamItem): string {
  return JSON.stringify([
    item.kind,
    item.turnId,
    item.kind === "tool"
      ? [item.tool, item.toolCallId, item.phase, item.streamKind]
      : item.kind === "reasoning"
        ? item.source
        : "",
  ]);
}

function keepRowIds(previous: StreamItem[], next: StreamItem[], scope: string): StreamItem[] {
  const ids = new Map<string, StreamItem[]>();
  for (const item of previous) {
    const key = rowKey(item);
    ids.set(key, [...(ids.get(key) ?? []), item]);
  }
  const counts = new Map<string, number>();
  return next.map((item) => {
    const key = rowKey(item);
    const occurrence = counts.get(key) ?? 0;
    counts.set(key, occurrence + 1);
    const previous = ids.get(key)?.shift();
    return {
      ...item,
      id: previous?.id ?? `${scope}:record:${key}:${occurrence}`,
      startedAt: previous?.startedAt ?? item.startedAt,
      endedAt: previous?.endedAt ?? item.endedAt,
    };
  });
}

export function reduceAgentEvent(
  state: StreamState,
  event: AgentRuntimeEvent,
  agent: string,
  receivedAt?: number | null,
): StreamState {
  const seq = sequence(event);
  const turn =
    event.turn_id ||
    (typeof event.data.turn_id === "string" ? event.data.turn_id : "") ||
    state.turnId ||
    `${agent}:turn:${seq}`;
  const dispatch = (current: StreamState, type: string, extra: Record<string, unknown> = {}) =>
    streamReducer(current, {
      type: "event",
      eventId: seq,
      receivedAt,
      event: {
        id: seq,
        type,
        data: { ...event.data, turn_id: turn, agent_id: "/root", sequence: seq, ...extra },
      },
    });
  if (event.name === "react.turn.begin") {
    const next = dispatch(state, "turn_start");
    const text = event.data.text;
    return typeof text === "string" && text
      ? {
          ...next,
          items: [
            ...next.items,
            {
              kind: "user",
              id: `${agent}:assignment:${seq}`,
              turnId: turn,
              text,
              delivery: "delivered",
            },
          ],
        }
      : next;
  }
  if (event.name === "react.turn.end") {
    let current = state;
    if (event.phase && event.phase !== "end") {
      const stopped = event.phase === "cancelled";
      current = dispatch(current, "error", {
        message: event.message || msg("common.agentExecutionEnded"),
        status: stopped ? "interrupted" : "failed",
      });
    }
    // The turn boundary must close tool/reasoning rows even when it also carries an error.
    return streamReducer(current, {
      type: "event",
      eventId: 0,
      receivedAt,
      event: { id: 0, type: "turn_end", data: { turn_id: turn } },
    });
  }
  const types: Record<string, string> = {
    "tool.call": "tool_call",
    "tool.result": "tool_result",
    "tool.failed": "tool_result",
    "tool.stream.delta": "tool_stream",
    "react.reasoning.delta": "reasoning",
    "react.content.delta": "thought",
    "react.final.delta": "thought",
    "react.thought.delta": "thought",
    "react.final": "final",
    "react.reflection": "reflection",
  };
  const type = types[event.name];
  if (type) return dispatch(state, type);
  if (
    [
      "tool.queued",
      "tool.admitted",
      "plan.updated",
      "react.agent.mail",
      "react.user.steer",
    ].includes(event.name)
  )
    return dispatch(state, "runtime_event", { event: { ...event, data: event.data } });
  return state;
}

export interface AgentStreamView {
  state: StreamState;
  loading: boolean;
  error: string | null;
}

export class AgentStream {
  private view: AgentStreamView = {
    state: createInitialStreamState(),
    loading: false,
    error: null,
  };
  private listeners = new Set<() => void>();
  private frontier = 0;
  private pending: AgentRuntimeEvent[] = [];
  private loading = false;
  private generation = 0;
  private viewers = 0;
  private disposed = false;
  constructor(
    readonly sessionId: string,
    readonly agentId: string,
  ) {}
  getSnapshot = () => this.view;
  subscribe = (listener: () => void) => {
    this.listeners.add(listener);
    return () => this.listeners.delete(listener);
  };
  private update(patch: Partial<AgentStreamView>) {
    if (this.disposed) return;
    this.view = { ...this.view, ...patch };
    for (const listener of this.listeners) listener();
  }
  retain = () => {
    this.viewers += 1;
    void this.refresh();
    return () => {
      this.viewers = Math.max(0, this.viewers - 1);
    };
  };
  recover = () => {
    if (this.viewers) void this.refresh();
  };
  receive(event: AgentRuntimeEvent) {
    if (this.disposed || event.data.agent_id !== this.agentId) return;
    if (this.loading) {
      this.pending.push(event);
      return;
    }
    const seq = sequence(event);
    if (!seq || seq <= this.frontier) return;
    this.frontier = seq;
    this.update({ state: reduceAgentEvent(this.view.state, event, this.agentId) });
  }
  refresh = async () => {
    const generation = ++this.generation;
    this.loading = true;
    this.pending = [];
    this.update({ loading: true, error: null });
    try {
      const snapshot = await api.agentEvents(this.sessionId, this.agentId);
      if (this.disposed || generation !== this.generation) return;
      let state = createInitialStreamState();
      let frontier = 0;
      for (const value of snapshot.events) {
        const event = readAgentEvent(value);
        if (!event || event.data.agent_id !== this.agentId) continue;
        state = reduceAgentEvent(state, event, this.agentId, null);
        frontier = Math.max(frontier, sequence(event));
      }
      this.frontier = Math.max(frontier, snapshot.sequence);
      state = { ...state, items: keepRowIds(this.view.state.items, state.items, this.agentId) };
      this.loading = false;
      this.update({ state, loading: false });
      const pending = this.pending;
      this.pending = [];
      for (const event of pending) this.receive(event);
    } catch (failure) {
      if (this.disposed || generation !== this.generation) return;
      this.loading = false;
      const pending = this.pending;
      this.pending = [];
      for (const event of pending) this.receive(event);
      this.update({ loading: false, error: errorMessage(failure) });
    }
  };
  destroy() {
    this.disposed = true;
    this.generation += 1;
    this.pending = [];
    this.listeners.clear();
  }
}
