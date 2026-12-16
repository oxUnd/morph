import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { api } from "./api";
import { getToken } from "./auth";
import { type CanvasDocument, type CanvasItem, type CanvasRecord, emptyCanvas } from "./canvas";
import { CanvasRecovery } from "./canvas-recovery";
import { CanvasStore } from "./canvas-store";

vi.mock("./api", () => ({
  api: { listCanvas: vi.fn(), createCanvas: vi.fn(), saveCanvas: vi.fn() },
  errorMessage: (error: Error) => error.message,
  isApiError: (error: { status?: number }) => typeof error.status === "number",
}));
vi.mock("./auth", () => ({
  getToken: vi.fn(() => "owner"),
  getAuthSnapshot: () => ({ username: "owner" }),
}));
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

describe("canvas recovery and collaboration history", () => {
  afterEach(() => vi.restoreAllMocks());
  it("opens an offline unsaved draft and reconciles independent changes before saving", async () => {
    const base = { ...emptyCanvas(), items: [note] };
    vi.spyOn(CanvasRecovery.prototype, "read").mockResolvedValue({
      key: "draft",
      account: "owner",
      session: "session",
      base,
      document: { ...base, items: [{ ...note, text: "Offline direction" }] },
      updated_at: Date.now(),
    });
    vi.mocked(api.listCanvas).mockRejectedValueOnce(new Error("Offline"));
    const store = new CanvasStore("session");
    await store.load();
    expect(store.getSnapshot()).toMatchObject({
      ready: true,
      offline: true,
      recovered: true,
      dirty: true,
    });
    store.edit([{ ...note, text: "Offline direction", y: 40 }]);
    remote = [
      {
        id: "board",
        revision: "remote",
        updated_at: 1,
        meta: { ...base, items: [{ ...note, x: 400 }] },
      },
    ];
    await store.flush();
    expect(store.getSnapshot().offline).toBe(false);
    expect(store.getSnapshot().document.items[0]).toMatchObject({
      text: "Offline direction",
      x: 400,
      y: 40,
    });
    expect(api.saveCanvas).toHaveBeenCalledOnce();
  });
  it("undoes local text while preserving an independent remote position", async () => {
    const base = { ...emptyCanvas(), items: [note] };
    remote = [{ id: "board", revision: "base", updated_at: 1, meta: base }];
    const store = new CanvasStore("session");
    await store.load();
    store.edit([{ ...note, text: "My change" }]);
    remote = [
      {
        id: "board",
        revision: "next",
        updated_at: 2,
        meta: { ...base, items: [{ ...note, x: 500 }] },
      },
    ];
    await store.sync();
    store.undo();
    expect(store.getSnapshot().document.items[0]).toMatchObject({ text: note.text, x: 500 });
  });
});

it("accepts a complete server dependency chain without marking its new results stale", async () => {
  const first: CanvasItem = {
    id: "first",
    kind: "generation",
    modality: "text",
    prompt: "Brief",
    x: 0,
    y: 0,
    width: 360,
    height: 440,
    status: "idle",
  };
  const next: CanvasItem = { ...first, id: "next", x: 400, prompt: "Rewrite" };
  const base = {
    ...emptyCanvas(),
    items: [first, next],
    edges: [{ id: "input", source: first.id, target: next.id }],
  };
  remote = [{ id: "board", revision: "base", updated_at: 1, meta: base }];
  const store = new CanvasStore("session");
  await store.load();
  remote = [
    {
      id: "board",
      revision: "completed",
      updated_at: 2,
      meta: {
        ...base,
        items: [first, next].map((item) => ({
          ...item,
          status: "completed",
          output_text: `Completed ${item.id}`,
          versions: [
            {
              id: `v-${item.id}`,
              text: `Completed ${item.id}`,
              prompt: item.prompt,
              created_at: 1,
            },
          ],
          active_version: `v-${item.id}`,
          fingerprint: "native-fingerprint",
        })),
      },
    },
  ];
  await store.sync();
  expect(
    store.getSnapshot().document.items.map((item) => item.kind === "generation" && item.status),
  ).toEqual(["completed", "completed"]);
  expect(store.getSnapshot().dirty).toBe(false);
});

describe("shared canvas races", () => {
  it("waits for a pending poll before saving a new board", async () => {
    const store = new CanvasStore("session");
    await store.load();
    let release = () => {};
    vi.mocked(api.listCanvas).mockImplementationOnce(
      () =>
        new Promise((resolve) => {
          release = () => resolve({ nodes: [] });
        }),
    );
    const poll = store.sync();
    store.edit([note]);
    const saving = store.flush();
    expect(api.createCanvas).not.toHaveBeenCalled();
    release();
    await Promise.all([poll, saving]);
    expect(api.createCanvas).toHaveBeenCalledTimes(1);
    expect(store.getSnapshot().document.items).toEqual([note]);
    expect(store.getSnapshot().dirty).toBe(false);
  });

  it("drops pending edits and undo on downgrade even at the same revision", async () => {
    const store = new CanvasStore("session");
    await store.load();
    store.edit([note]);
    vi.mocked(api.listCanvas).mockResolvedValueOnce({ nodes: [], role: "viewer" });
    await store.sync();
    expect(store.getSnapshot()).toMatchObject({
      role: "viewer",
      dirty: false,
      canUndo: false,
      document: { items: [] },
    });
    await store.sync();
    await vi.advanceTimersByTimeAsync(1000);
    expect(api.createCanvas).not.toHaveBeenCalled();
  });

  it("preserves a peer's text during a drag and never revives a deleted card", async () => {
    remote = [{ id: "board", meta: { ...emptyCanvas(), items: [note] }, updated_at: 1 }];
    const store = new CanvasStore("session");
    await store.load();
    const base = store.getSnapshot().document;
    const next = { ...base, items: [{ ...note, x: 80 }] };
    remote[0].meta = { ...base, items: [{ ...note, text: "peer" }] };
    await store.sync();
    store.applyGesture(base, next);
    expect(store.getSnapshot().document.items[0]).toMatchObject({ text: "peer", x: 80 });
    await store.flush();
    remote[0].meta = emptyCanvas();
    await store.sync();
    expect(() => store.applyGesture(base, next)).toThrow(/changed during the drag/);
    expect(store.getSnapshot().document.items).toEqual([]);
  });
});

it("skips an unchanged board without discarding permission updates", async () => {
  remote = [
    { id: "board", meta: { ...emptyCanvas(), items: [note] }, revision: "r", updated_at: 1 },
  ];
  const store = new CanvasStore("session");
  await store.load();
  const before = store.getSnapshot();
  const changed = vi.fn();
  store.subscribe(changed);
  await store.sync();
  expect(changed).not.toHaveBeenCalled();
  expect(store.getSnapshot()).toBe(before);
  vi.mocked(api.listCanvas).mockResolvedValue({ nodes: remote, role: "viewer" });
  await store.sync();
  expect(changed).toHaveBeenCalled();
  expect(store.getSnapshot().role).toBe("viewer");
});
