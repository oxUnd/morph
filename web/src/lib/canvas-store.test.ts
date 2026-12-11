import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { api } from "./api";
import { getToken } from "./auth";
import { type CanvasDocument, type CanvasItem, type CanvasRecord, emptyCanvas } from "./canvas";
import { CanvasStore } from "./canvas-store";

vi.mock("./api", () => ({
  api: { listCanvas: vi.fn(), createCanvas: vi.fn(), saveCanvas: vi.fn() },
  errorMessage: (error: Error) => error.message,
  isApiError: (error: { status?: number }) => typeof error.status === "number",
}));
vi.mock("./auth", () => ({ getToken: vi.fn(() => "owner") }));
const note: CanvasItem = {
  id: "note",
  kind: "note",
  text: "Direction",
  x: -50,
  y: 10,
  width: 280,
  height: 220,
};
let remote: CanvasRecord[];

beforeEach(() => {
  vi.useFakeTimers();
  remote = [];
  vi.mocked(getToken).mockReturnValue("owner");
  vi.mocked(api.listCanvas).mockImplementation(async () => ({ nodes: structuredClone(remote) }));
  vi.mocked(api.createCanvas).mockImplementation(async (_session, document) => {
    remote = [{ id: "board", meta: structuredClone(document), updated_at: 1 }];
    return { id: "board", revision: JSON.stringify(document) };
  });
  vi.mocked(api.saveCanvas).mockImplementation(async (_session, _id, document) => {
    remote = [{ id: "board", meta: structuredClone(document), updated_at: 2 }];
    return { id: "board", revision: JSON.stringify(document) };
  });
});
afterEach(() => {
  vi.clearAllTimers();
  vi.useRealTimers();
  vi.resetAllMocks();
});

describe("session canvas persistence", () => {
  it("loads the board while preserving unrelated legacy records", async () => {
    remote = [
      { id: "legacy", meta: { kind: "old-node" }, updated_at: 0 },
      { id: "board", meta: { ...emptyCanvas(), items: [note] }, updated_at: 1 },
    ];
    const store = new CanvasStore("session");
    await store.load();
    expect(store.getSnapshot().document.items).toEqual([note]);
    expect(store.getSnapshot().dirty).toBe(false);
    expect(api.createCanvas).not.toHaveBeenCalled();
  });

  it("creates once, debounces edits and restores the saved layout", async () => {
    const store = new CanvasStore("session");
    await store.load();
    store.edit([note]);
    store.edit([{ ...note, x: 120 }]);
    expect(api.createCanvas).not.toHaveBeenCalled();
    await vi.advanceTimersByTimeAsync(500);
    expect(api.createCanvas).toHaveBeenCalledTimes(1);
    expect(store.getSnapshot().dirty).toBe(false);
    const reopened = new CanvasStore("session");
    await reopened.load();
    expect(reopened.getSnapshot().document.items[0].x).toBe(120);
    store.edit([{ ...note, x: 200 }]);
    await store.flush();
    expect(api.saveCanvas).toHaveBeenCalledTimes(1);
    expect(api.createCanvas).toHaveBeenCalledTimes(1);
  });

  it("retains newer edits when an older save completes", async () => {
    const store = new CanvasStore("session");
    await store.load();
    let finish: (value: { id: string; revision: string }) => void = () => {};
    vi.mocked(api.createCanvas).mockImplementationOnce(
      (_session, document) =>
        new Promise((resolve) => {
          finish = (value) => {
            remote = [{ id: "board", meta: structuredClone(document), updated_at: 1 }];
            resolve(value);
          };
        }),
    );
    store.edit([note]);
    const saving = store.flush();
    await Promise.resolve();
    store.edit([{ ...note, x: 500 }]);
    finish({ id: "board", revision: JSON.stringify({ ...emptyCanvas(), items: [note] }) });
    await saving;
    expect(store.getSnapshot().document.items[0].x).toBe(500);
    expect(store.getSnapshot().dirty).toBe(true);
    await vi.advanceTimersByTimeAsync(500);
    expect((remote[0].meta as CanvasDocument).items[0].x).toBe(500);
    expect(store.getSnapshot().dirty).toBe(false);
  });

  it("preserves unsaved edits and allows an explicit retry after a network failure", async () => {
    const store = new CanvasStore("session");
    await store.load();
    store.edit([note]);
    vi.mocked(api.createCanvas).mockRejectedValueOnce(new Error("Offline"));
    await store.flush();
    expect(store.getSnapshot().dirty).toBe(true);
    expect(store.getSnapshot().error).toContain("Offline");
    await vi.advanceTimersByTimeAsync(5000);
    expect(api.createCanvas).toHaveBeenCalledTimes(1);
    await store.flush();
    expect(store.getSnapshot().dirty).toBe(false);
    expect(store.getSnapshot().error).toBeNull();
  });

  it("requires explicit conflict resolution and rejects unsupported versions", async () => {
    remote = [
      {
        id: "board",
        meta: { ...emptyCanvas(), items: [note] },
        revision: "initial",
        updated_at: 1,
      },
    ];
    const store = new CanvasStore("session");
    await store.load();
    store.edit([{ ...note, x: 10 }]);
    remote = [
      {
        id: "board",
        meta: { ...emptyCanvas(), items: [{ ...note, x: 20 }] },
        revision: "remote-change",
        updated_at: 2,
      },
    ];
    await store.sync();
    expect(store.getSnapshot().conflicts).toContain("note.x");
    expect(store.getSnapshot().document.items[0].x).toBe(10);
    store.resolveConflict(true);
    await store.flush();
    expect(api.saveCanvas).toHaveBeenLastCalledWith(
      "session",
      "board",
      expect.any(Object),
      "remote-change",
    );
    expect(api.createCanvas).not.toHaveBeenCalled();
    remote = [{ id: "future-board", meta: { ...emptyCanvas(), version: 2 }, updated_at: 3 }];
    const future = new CanvasStore("session");
    await future.load();
    future.edit([note]);
    expect(future.getSnapshot().ready).toBe(false);
    expect(future.getSnapshot().document.items).toEqual([]);
    expect(future.getSnapshot().error).toContain("Could not open canvas");
  });

  it("coalesces note typing into one undo step and supports undo after a save", async () => {
    const store = new CanvasStore("session");
    await store.load();
    store.edit([note]);
    store.edit([{ ...note, text: "a" }], "note:note");
    store.edit([{ ...note, text: "ab" }], "note:note");
    store.undo();
    expect(store.getSnapshot().document.items).toEqual([note]);
    store.redo();
    await store.flush();
    store.undo();
    expect(store.getSnapshot().dirty).toBe(true);
    await store.flush();
    expect((remote[0].meta as CanvasDocument).items).toEqual([note]);
  });

  it("never saves through another account or shares state across sessions", async () => {
    const first = new CanvasStore("first");
    const second = new CanvasStore("second");
    await first.load();
    first.edit([note]);
    expect(second.getSnapshot().document.items).toEqual([]);
    vi.mocked(getToken).mockReturnValue("someone-else");
    await first.flush();
    expect(first.getSnapshot().error).toContain("original account");
    expect(api.createCanvas).not.toHaveBeenCalled();
  });

  it("clears the board, comments, members and undo state when shared access is revoked", async () => {
    vi.mocked(api.listCanvas).mockResolvedValueOnce({
      nodes: [
        {
          id: "board",
          meta: { ...emptyCanvas(), items: [note] },
          revision: "saved",
          updated_at: 1,
        },
      ],
      role: "editor",
      members: [{ user_id: "member", username: "member", role: "editor" }],
      comments: [
        { id: "comment", item_id: "note", text: "Review", author: "owner", created_at: 1 },
      ],
    });
    const store = new CanvasStore("shared");
    await store.load();
    store.edit([{ ...note, x: 10 }]);
    vi.mocked(api.listCanvas).mockRejectedValueOnce(
      Object.assign(new Error("Forbidden"), { status: 403 }),
    );
    await store.sync();
    expect(store.getSnapshot()).toEqual(
      expect.objectContaining({
        ready: false,
        dirty: false,
        canUndo: false,
        role: "viewer",
        members: [],
        comments: [],
        conflicts: [],
      }),
    );
    expect(store.getSnapshot().document).toEqual(emptyCanvas());
    await store.flush();
    expect(api.saveCanvas).not.toHaveBeenCalled();
  });
});
