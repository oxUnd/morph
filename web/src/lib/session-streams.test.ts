import { afterEach, describe, expect, it, vi } from "vitest";
import { api } from "./api";
import { SessionStreams } from "./session-streams";

vi.mock("./auth", () => ({ authHeaders: () => ({}), clearAuth: vi.fn() }));
vi.mock("./api", () => ({
  api: { sendTurn: vi.fn(), postAction: vi.fn() },
  errorMessage: (error: Error) => error.message,
}));
afterEach(() => {
  vi.unstubAllGlobals();
  vi.clearAllMocks();
  vi.useRealTimers();
});
function event(type: string, data: unknown, id = 0) {
  return { id, event: type, data: JSON.stringify(data) };
}
function fixture() {
  const signals: AbortSignal[] = [];
  vi.stubGlobal(
    "fetch",
    vi.fn((_url, init: RequestInit) => {
      signals.push(init.signal as AbortSignal);
      return new Promise((_resolve, reject) =>
        init.signal?.addEventListener("abort", () =>
          reject(new DOMException("Aborted", "AbortError")),
        ),
      );
    }),
  );
  const registry = new SessionStreams(vi.fn());
  return { registry, signals };
}
describe("session stream ownership", () => {
  it("keeps reusable files with each draft and sends them through the running turn queue", async () => {
    const { registry } = fixture();
    const first = registry.get("first");
    const second = registry.get("second");
    const file = {
      root: "output" as const,
      path: "image.png",
      name: "image.png",
      mime: "image/png",
      type: "file" as const,
      size_bytes: 10,
      modified_at: 1,
    };
    first.attach(file);
    first.attach(file);
    expect(first.getSnapshot().files).toHaveLength(1);
    expect(second.getSnapshot().files).toHaveLength(0);
    first.setDraft("Edit this");
    first.receive(event("turn_start", { turn_id: "running" }));
    vi.mocked(api.postAction).mockRejectedValueOnce(new Error("Try again"));
    await expect(first.sendPrompt("Edit this")).rejects.toThrow("Try again");
    expect(first.getSnapshot().files).toHaveLength(1);
    expect(first.getSnapshot().draft).toBe("Edit this");
    vi.mocked(api.postAction).mockResolvedValue({ accepted: true });
    await first.sendPrompt("Edit this");
    expect(api.postAction).toHaveBeenLastCalledWith(
      "first",
      "prompt",
      expect.objectContaining({
        turn_id: "running",
        expedite: false,
        attachments: [{ root: "output", path: "image.png" }],
      }),
    );
    expect(first.getSnapshot().files).toHaveLength(0);
    expect(first.getSnapshot().draft).toBe("");
    registry.dispose();
  });
  it("keeps running sessions independent off screen and closes idle background streams", async () => {
    vi.useFakeTimers();
    const { registry, signals } = fixture();
    const first = registry.get("one"),
      second = registry.get("two");
    const leaveFirst = first.retain();
    first.receive(event("turn_start", { turn_id: "first" }));
    first.setDraft("Keep this draft");
    leaveFirst();
    const leaveSecond = second.retain();
    second.receive(event("turn_start", { turn_id: "second" }));
    second.setDraft("Independent draft");
    await vi.advanceTimersByTimeAsync(150);
    expect(signals[0].aborted).toBe(false);
    first.receive(event("final", { turn_id: "first", text: "Background reply" }));
    first.receive(event("turn_end", { turn_id: "first" }));
    expect(signals[0].aborted).toBe(true);
    expect(signals[1].aborted).toBe(false);
    expect(registry.getSnapshot().one).toMatchObject({ running: false, unread: true });
    expect(second.getSnapshot().state.turnId).toBe("second");
    expect(first.getSnapshot().draft).toBe("Keep this draft");
    expect(second.getSnapshot().draft).toBe("Independent draft");
    leaveSecond();
    registry.dispose();
  });
  it("queues feedback for the exact turn and waits for the consumption event to confirm delivery", async () => {
    const { registry } = fixture();
    const stream = registry.get("one");
    const leave = stream.retain();
    stream.receive(event("turn_start", { turn_id: "running" }));
    stream.setDraft("Use the smaller patch");
    vi.mocked(api.postAction).mockResolvedValue({ accepted: true });
    await stream.sendPrompt(stream.getSnapshot().draft);
    expect(api.postAction).toHaveBeenCalledWith("one", "prompt", {
      turn_id: "running",
      text: "Use the smaller patch",
      expedite: false,
    });
    expect(api.sendTurn).not.toHaveBeenCalled();
    expect(stream.getSnapshot().draft).toBe("");
    expect(stream.getSnapshot().state.items[0]).toMatchObject({
      delivery: "queued",
      turnId: "running",
    });
    stream.receive(
      event("runtime_event", {
        turn_id: "running",
        agent_id: "/root",
        event: { name: "react.user.steer", data: { text: "Use the smaller patch" } },
      }),
    );
    expect(stream.getSnapshot().state.items).toHaveLength(1);
    expect(stream.getSnapshot().state.items[0]).toMatchObject({ delivery: "delivered" });
    leave();
    registry.dispose();
  });
  it("preserves rejected feedback and never silently starts another turn", async () => {
    const { registry } = fixture();
    const stream = registry.get("one");
    stream.receive(event("turn_start", { turn_id: "old" }));
    stream.setDraft("Important correction");
    vi.mocked(api.postAction).mockRejectedValue(
      new Error("The turn already ended. Please send again."),
    );
    await expect(stream.sendPrompt(stream.getSnapshot().draft)).rejects.toThrow("already ended");
    expect(stream.getSnapshot().draft).toBe("Important correction");
    expect(stream.getSnapshot().state.items).toEqual([]);
    expect(api.sendTurn).not.toHaveBeenCalled();
    registry.dispose();
  });
  it("preserves edits made while a send is pending", async () => {
    const { registry } = fixture();
    const stream = registry.get("one");
    let accept!: (data: { turn_id: string; status: string }) => void;
    vi.mocked(api.sendTurn).mockReturnValue(
      new Promise((resolve) => {
        accept = resolve;
      }),
    );
    stream.setDraft("Original");
    const send = stream.sendPrompt("Original");
    stream.setDraft("Next message");
    accept({ turn_id: "new", status: "running" });
    await send;
    expect(stream.getSnapshot().draft).toBe("Next message");
    expect(stream.getSnapshot().state.turnId).toBe("new");
    registry.dispose();
  });
  it("targets stop, preserves drafts and ignores stale terminal events", async () => {
    const { registry } = fixture();
    const stream = registry.get("one");
    stream.receive(event("turn_start", { turn_id: "current" }));
    stream.setDraft("Continue later");
    vi.mocked(api.postAction).mockResolvedValue({ accepted: true });
    await stream.stop();
    expect(api.postAction).toHaveBeenCalledWith("one", "cancel", { turn_id: "current" });
    expect(stream.getSnapshot().stopping).toBe(true);
    stream.receive(event("turn_end", { turn_id: "stale" }));
    expect(stream.getSnapshot().state.turnId).toBe("current");
    stream.receive(event("turn_end", { turn_id: "current", status: "interrupted" }));
    expect(stream.getSnapshot().draft).toBe("Continue later");
    expect(stream.getSnapshot().state.items.some((item) => item.kind === "final")).toBe(false);
    registry.dispose();
  });
});

it("does not leave feedback queued if completion beats the HTTP acknowledgement", async () => {
  const { registry } = fixture();
  const stream = registry.get("one");
  stream.receive(event("turn_start", { turn_id: "ending" }));
  let accept!: (value: { accepted: boolean }) => void;
  vi.mocked(api.postAction).mockReturnValue(
    new Promise((resolve) => {
      accept = resolve;
    }),
  );
  stream.setDraft("Late feedback");
  const pending = stream.sendPrompt("Late feedback");
  stream.receive(event("turn_end", { turn_id: "ending" }));
  accept({ accepted: true });
  await pending;
  expect(stream.getSnapshot().state.turnId).toBeNull();
  expect(stream.getSnapshot().state.items[0]).toMatchObject({ delivery: "unconfirmed" });
  registry.dispose();
});
