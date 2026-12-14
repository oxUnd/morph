import { IDBFactory, IDBKeyRange } from "fake-indexeddb";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { type CanvasDocument, emptyCanvas } from "./canvas";
import { CanvasRecovery } from "./canvas-recovery";

let account = "alice";
vi.mock("./auth", () => ({ getAuthSnapshot: () => ({ username: account }) }));
const draft = (text: string): CanvasDocument => ({
  ...emptyCanvas(),
  items: [{ id: "note", kind: "note", text, x: 0, y: 0, width: 280, height: 220 }],
});
beforeEach(() => {
  account = "alice";
  vi.stubGlobal("indexedDB", new IDBFactory());
  vi.stubGlobal("IDBKeyRange", IDBKeyRange);
  sessionStorage.clear();
});
afterEach(() => {
  vi.restoreAllMocks();
  vi.unstubAllGlobals();
});

describe("durable canvas drafts", () => {
  it("persists the exact draft/base across reload and removes only the saved tab entry", async () => {
    const recovery = new CanvasRecovery("board");
    await recovery.write(draft("Unsaved"), draft("Saved"), true);
    expect(await new CanvasRecovery("board").read()).toMatchObject({
      account: "alice",
      document: draft("Unsaved"),
      base: draft("Saved"),
    });
    await recovery.write(draft("Unsaved"), draft("Unsaved"), false);
    expect(await recovery.read()).toBeNull();
  });
  it("finds a closed tab's draft without crossing account or board boundaries", async () => {
    const recovery = new CanvasRecovery("board");
    await recovery.write(draft("Alice"), emptyCanvas(), true);
    sessionStorage.setItem("morph.canvas.tab", "new-tab");
    expect((await new CanvasRecovery("board").read())?.document).toEqual(draft("Alice"));
    expect(await new CanvasRecovery("other-board").read()).toBeNull();
    account = "bob";
    expect(await new CanvasRecovery("board").read()).toBeNull();
    await new CanvasRecovery("board").write(draft("Bob"), emptyCanvas(), true);
    account = "alice";
    expect((await new CanvasRecovery("board").read())?.document).toEqual(draft("Alice"));
  });
  it("keeps the ten latest drafts in a board and ignores drafts older than thirty days", async () => {
    let now = 1_800_000_000_000;
    vi.spyOn(Date, "now").mockImplementation(() => now);
    for (let index = 0; index < 12; index++) {
      sessionStorage.setItem("morph.canvas.tab", `tab-${index}`);
      await new CanvasRecovery("board").write(draft(`Draft ${index}`), emptyCanvas(), true);
      now++;
    }
    sessionStorage.setItem("morph.canvas.tab", "tab-0");
    expect((await new CanvasRecovery("board").read())?.document).toEqual(draft("Draft 11"));
    now += 31 * 86400000;
    expect(await new CanvasRecovery("board").read()).toBeNull();
  });
  it("does not save the previous account's document after an account switch during database opening", async () => {
    const recovery = new CanvasRecovery("board");
    const pending = recovery.write(draft("Alice private"), emptyCanvas(), true);
    account = "bob";
    await pending;
    expect(await recovery.read()).toBeNull();
    account = "alice";
    expect(await recovery.read()).toBeNull();
  });
  it("continues recovery when session storage is blocked", async () => {
    vi.spyOn(Storage.prototype, "getItem").mockImplementation(() => {
      throw new Error("Storage blocked");
    });
    const recovery = new CanvasRecovery("board");
    await recovery.write(draft("Recover"), emptyCanvas(), true);
    expect((await recovery.read())?.document).toEqual(draft("Recover"));
  });
});

it("recovers compressed operation checkpoints and their retry identity", async () => {
  const recovery = new CanvasRecovery("collab");
  const text = "shared content ".repeat(700);
  const pending = { operationId: "op-test", revision: "base", seq: 7 };
  await recovery.write(draft(`${text}!`), draft(text), true, pending);
  expect(await recovery.read()).toMatchObject({
    ...pending,
    document: draft(`${text}!`),
    base: draft(text),
  });
});
