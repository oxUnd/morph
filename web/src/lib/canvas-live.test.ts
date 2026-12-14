import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { api } from "./api";
import { type CanvasDocument, emptyCanvas } from "./canvas";
import { diffCanvas } from "./canvas-operations";
import { CanvasRecovery } from "./canvas-recovery";
import { CanvasStore } from "./canvas-store";
import { diffText } from "./canvas-text";
import type { ServerMessage } from "./canvas-wire";

vi.mock("./auth", () => ({
  getToken: () => "test-account",
  getAuthSnapshot: () => ({ username: "alice" }),
}));
const board = (text = "Hello", x = 0, y = 0): CanvasDocument => ({
  ...emptyCanvas(),
  items: [{ kind: "note", id: "n", x, y, width: 200, height: 200, text }],
});
const meta = { operation_api: true, role: "editor" as const, workflow_api: true, seq: 5 };
const ready = {
  type: "ready" as const,
  revision: "base",
  client: "me",
  epoch: "room",
  meta,
  states: {},
};
let socket: Socket;
class Socket {
  readyState = 1;
  sent: { type: string; id: string; seq: number; base: string; delta: unknown }[] = [];
  constructor() {
    socket = this;
  }
  onopen = () => {};
  onmessage = (_event: { data: string }) => {};
  onclose = (_event: { code: number }) => {};
  send(value: string) {
    this.sent.push(JSON.parse(value));
  }
  deliver(message: ServerMessage) {
    this.onmessage({ data: JSON.stringify(message) });
  }
  close() {
    this.readyState = 3;
    this.onclose({ code: 1006 });
  }
}
let store: CanvasStore;
let stop: () => void;
beforeEach(() => {
  vi.useFakeTimers();
  vi.stubGlobal("WebSocket", Socket);
  vi.spyOn(api, "listCanvas").mockResolvedValue({
    ...meta,
    nodes: [{ id: "board", meta: board(), revision: "base", updated_at: 1 }],
  });
  store = new CanvasStore("session");
});
async function start() {
  await store.load();
  stop = store.connect();
  socket.onopen();
  socket.deliver(ready);
}
afterEach(() => {
  stop?.();
  vi.clearAllTimers();
  vi.useRealTimers();
  vi.unstubAllGlobals();
  vi.restoreAllMocks();
});

describe("live canvas store", () => {
  it("keeps a recovered conflict pending until the user resolves it against the latest cursor", async () => {
    vi.spyOn(CanvasRecovery.prototype, "read").mockResolvedValueOnce({
      key: "draft",
      session: "session",
      account: "alice",
      updated_at: 1,
      base: board("Hello", 2),
      document: board("Hello", 3),
    });
    await start();
    expect(store.getSnapshot().conflicts).toContain("n.x");
    await vi.advanceTimersByTimeAsync(1000);
    expect(socket.sent.filter((m) => m.type === "edit")).toHaveLength(0);
    store.resolveConflict(false);
    expect(store.getSnapshot().document.items[0].x).toBe(0);
    expect(store.getSnapshot().dirty).toBe(false);
  });
  it("rebases a stale in-flight edit without tearing positions or losing words", async () => {
    await start();
    store.change(board("My Hello", 15, 0));
    const first = store.flush();
    const pending = socket.sent.at(-1);
    const remote = board("Hello there", 0, 25);
    const { updates } = diffText(board(), remote);
    socket.deliver({
      type: "commit",
      sender: "other",
      id: pending?.id ?? "",
      seq: 6,
      base: "base",
      revision: "peer",
      delta: diffCanvas(board(), remote),
      updates,
    });
    socket.deliver({ type: "rejected", id: pending?.id ?? "", status: 409 });
    await first;
    const combined = board("My Hello there", 15, 0);
    expect(store.getSnapshot().document).toEqual(combined);
    expect(store.getSnapshot().conflicts).toEqual([]);
    await vi.advanceTimersByTimeAsync(150);
    expect(socket.sent.filter((m) => m.type === "edit").at(-1)).toMatchObject({
      seq: 6,
      base: "peer",
      delta: diffCanvas(remote, combined),
    });
  });
  it("caps batching during continuous typing and reconnects with the last confirmed sequence", async () => {
    await start();
    for (let i = 0; i < 6; i++) {
      store.change(board(`Hello${i}`), "note:n");
      await vi.advanceTimersByTimeAsync(90);
    }
    expect(socket.sent.filter((m) => m.type === "edit")).toHaveLength(1);
    socket.close();
    await vi.advanceTimersByTimeAsync(850);
    socket.onopen();
    expect(socket.sent[0]).toMatchObject({ type: "join", seq: 5, revision: "base", epoch: "room" });
    socket.deliver(ready);
    await vi.advanceTimersByTimeAsync(150);
    expect(socket.sent.filter((m) => m.type === "edit")).toHaveLength(1);
  });
});
