import { describe, expect, it, vi } from "vitest";
import type { AgentEventSnapshot, AgentRuntimeEvent } from "@/types/agents";
import { AgentStream } from "./agent-stream";
import { api } from "./api";
import { SessionStreams } from "./session-streams";
import { createInitialStreamState, streamReducer } from "./stream-reducer";

function event(
  seq: number,
  name: string,
  data: Record<string, unknown> = {},
  agent = "/root/reader",
): AgentRuntimeEvent {
  return {
    name,
    phase: name === "react.turn.end" ? "end" : "delta",
    turn_id: "child-turn",
    data: { ...data, agent_id: agent, agent_event_sequence: seq },
  };
}
const begin = event(1, "react.turn.begin", { text: "Inspect the workspace" });
function snapshot(events: AgentRuntimeEvent[], sequence = events.length): AgentEventSnapshot {
  return { events: events.map((entry) => JSON.stringify(entry)), sequence };
}

describe("independent agent streams", () => {
  it("reconciles live bytes with a coalesced subscription frontier without duplicates or loss", async () => {
    let resolve!: (value: AgentEventSnapshot) => void;
    vi.spyOn(api, "agentEvents").mockReturnValue(
      new Promise((accept) => {
        resolve = accept;
      }),
    );
    const stream = new AgentStream("session", "/root/reader");
    const loading = stream.refresh();
    stream.receive(event(2, "react.reasoning.delta", { text: "first " }));
    stream.receive(event(3, "react.reasoning.delta", { text: "second " }));
    stream.receive(event(4, "react.reasoning.delta", { text: "third" }));
    resolve(snapshot([begin, event(3, "react.reasoning.delta", { text: "first second " })], 3));
    await loading;
    const rows = stream.getSnapshot().state.items;
    expect(rows.filter((item) => item.kind === "reasoning").map((item) => item.text)).toEqual([
      "first second third",
    ]);
    stream.receive(event(4, "react.reasoning.delta", { text: "third" }));
    expect(stream.getSnapshot().state.items).toEqual(rows);
    stream.destroy();
  });

  it("keeps call/process/result in one invocation and closes a completed child independently", async () => {
    const events = [
      begin,
      event(2, "tool.call", { tool: "exec", tool_call_id: "call", args: { command: "build" } }),
      event(3, "tool.stream.delta", {
        tool: "exec",
        tool_call_id: "call",
        kind: "stdout",
        text: "Building",
      }),
      event(4, "tool.result", {
        tool: "exec",
        tool_call_id: "call",
        result: { ok: true, data: { stdout: "Done" } },
      }),
      event(5, "react.final", { text: "Child result" }),
      event(6, "react.turn.end"),
    ];
    vi.spyOn(api, "agentEvents").mockResolvedValue(snapshot(events, 6));
    const stream = new AgentStream("session", "/root/reader");
    await stream.refresh();
    expect(stream.getSnapshot().state.items.map((item) => item.kind)).toEqual([
      "user",
      "tool",
      "tool",
      "tool",
      "final",
    ]);
    expect(stream.getSnapshot().state.turnId).toBeNull();
    const ids = stream.getSnapshot().state.items.map((item) => item.id);
    await stream.refresh();
    expect(stream.getSnapshot().state.items.map((item) => item.id)).toEqual(ids);
    stream.destroy();
  });

  it("routes scoped child deltas away from the parent and other children", async () => {
    vi.spyOn(api, "agentEvents").mockResolvedValue(snapshot([begin], 1));
    const registry = new SessionStreams(vi.fn());
    const parent = registry.get("session");
    const reader = parent.getAgent("/root/reader");
    const other = parent.getAgent("/root/other");
    await reader.refresh();
    parent.receive({
      id: 2,
      event: "runtime_event",
      data: JSON.stringify({
        agent_id: "/root/reader",
        event: event(2, "react.reasoning.delta", { text: "Private child thought" }),
      }),
    });
    expect(parent.getSnapshot().state.items).toEqual([]);
    expect(reader.getSnapshot().state.items.at(-1)).toMatchObject({
      kind: "reasoning",
      text: "Private child thought",
    });
    expect(other.getSnapshot().state.items).toEqual([]);
    expect(
      registry.get("different-session").getAgent("/root/reader").getSnapshot().state.items,
    ).toEqual([]);
    registry.dispose();
  });

  it("ignores foreign records in snapshots and live events, and rejects late stale responses", async () => {
    let resolve!: (value: AgentEventSnapshot) => void;
    const fetch = vi
      .spyOn(api, "agentEvents")
      .mockReturnValueOnce(
        new Promise((accept) => {
          resolve = accept;
        }),
      )
      .mockResolvedValue(snapshot([begin, event(2, "react.final", { text: "Current" })], 2));
    const stream = new AgentStream("session", "/root/reader");
    const older = stream.refresh();
    await stream.refresh();
    resolve(snapshot([begin, event(2, "react.final", { text: "Stale" })], 2));
    await older;
    stream.receive(event(3, "react.final", { text: "Foreign" }, "/root/other"));
    expect(stream.getSnapshot().state.items.at(-1)).toMatchObject({ text: "Current" });
    fetch.mockResolvedValue(
      snapshot([event(3, "react.final", { text: "Foreign" }, "/root/other")], 3),
    );
    await stream.refresh();
    expect(stream.getSnapshot().state.items).toEqual([]);
    stream.destroy();
  });

  it("retains existing output after a failed recovery and accepts live updates before retry", async () => {
    const fetch = vi
      .spyOn(api, "agentEvents")
      .mockResolvedValueOnce(snapshot([begin], 1))
      .mockRejectedValueOnce(new Error("Offline"));
    const stream = new AgentStream("session", "/root/reader");
    await stream.refresh();
    await stream.refresh();
    expect(stream.getSnapshot().error).toBe("Offline");
    stream.receive(event(2, "react.final", { text: "Live result" }));
    expect(stream.getSnapshot().state.items.at(-1)).toMatchObject({ text: "Live result" });
    fetch.mockResolvedValue(snapshot([begin, event(2, "react.final", { text: "Live result" })], 2));
    await stream.refresh();
    expect(stream.getSnapshot().error).toBeNull();
    stream.destroy();
  });

  it("restores root snapshots without importing child calls or answers", () => {
    const state = streamReducer(createInitialStreamState(), {
      type: "event",
      eventId: 1,
      event: {
        id: 1,
        type: "snapshot",
        data: {
          turn_id: "root-turn",
          status: "completed",
          events: [
            event(1, "react.final", { text: "Child result" }),
            { name: "react.final", turn_id: "root-turn", data: { text: "Root result" } },
          ],
        },
      },
    });
    expect(state.items.map((item) => (item.kind === "final" ? item.text : ""))).toEqual([
      "Root result",
    ]);
  });
});
