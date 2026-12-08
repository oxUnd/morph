import { describe, expect, it } from "vitest";
import { createInitialStreamState, streamReducer } from "./stream-reducer";

describe("background job lifecycle", () => {
  it("refreshes job inspection independently of tool and turn completion without inserting feed rows", () => {
    let state = createInitialStreamState();
    for (const [index, name] of ["process.started", "process.completed"].entries()) {
      const version = state.jobsVersion;
      state = streamReducer(state, {
        type: "event",
        eventId: index + 1,
        event: { id: index + 1, type: "runtime_event", data: { turn_id: "turn", event: { name } } },
      });
      expect(state.jobsVersion).toBeGreaterThan(version);
      expect(state.items).toEqual([]);
    }
    const version = state.jobsVersion;
    state = streamReducer(state, {
      type: "event",
      eventId: 3,
      event: {
        id: 3,
        type: "runtime_event",
        data: { agent_id: "/root/child", event: { name: "process.started" } },
      },
    });
    expect(state.jobsVersion).toBe(version);
    state = streamReducer(state, {
      type: "event",
      eventId: 4,
      event: {
        id: 4,
        type: "snapshot",
        data: { turn_id: "turn", status: "completed", events: [] },
      },
    });
    expect(state.jobsVersion).toBeGreaterThan(version);
    expect(streamReducer(state, { type: "reset" }).jobsVersion).toBe(0);
  });
});
