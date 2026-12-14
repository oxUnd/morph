import { describe, expect, it } from "vitest";
import { type CanvasDocument, type CanvasItem, canvasSchema, emptyCanvas } from "./canvas";
import { mergeCanvas, mergeOrderedCanvas } from "./canvas-document";
import { applyDelta, diffCanvas, rebaseHistory } from "./canvas-operations";

const box = { x: 0, y: 0, width: 240, height: 180 };
const note: CanvasItem = { ...box, kind: "note", id: "a", text: "original" };
const second: CanvasItem = { ...note, id: "b" };
const frame: CanvasItem = { ...box, id: "frame", kind: "frame", title: "Frame" };
const target: CanvasItem = {
  ...box,
  kind: "generation",
  modality: "image",
  id: "target",
  prompt: "style",
  versions: [],
};
const input = { id: "first", source: note.id, target: target.id };
const other = { id: "other", source: second.id, target: target.id };
function board(...items: CanvasItem[]): CanvasDocument {
  return { ...emptyCanvas(), items };
}

describe("incremental canvas operations", () => {
  it("encodes a move without resending the card, board or stacking order", () => {
    const card = { ...note, text: "x".repeat(20000) };
    const base = board(card, second);
    const next = board({ ...card, x: 40 }, second);
    const delta = diffCanvas(base, next);
    expect(delta).toEqual({ v: 1, items: { patch: [{ id: "a", set: { x: 40, y: 0 } }] } });
    expect(applyDelta(base, delta)).toEqual(next);
    expect(diffCanvas(base, base)).toEqual({ v: 1 });
  });

  it("round trips serialized edits, frame membership, removals and ordering", () => {
    const base = board({ ...note, locked: true }, target);
    const grouped = {
      ...board(frame, target, { ...note, group: frame.id }, second),
      edges: [input, other],
      settings: { snap: false },
    };
    const reordered = {
      ...grouped,
      items: [...grouped.items].reverse(),
      edges: [other, { ...input, strength: 0.5 }],
    };
    const snapshots = [
      emptyCanvas(),
      base,
      grouped,
      reordered,
      { ...base, edges: [] },
      base,
      emptyCanvas(),
    ];
    let replay = snapshots[0];
    for (const snapshot of snapshots.slice(1)) {
      const delta = JSON.parse(JSON.stringify(diffCanvas(replay, snapshot)));
      replay = applyDelta(replay, delta);
      expect(replay).toEqual(canvasSchema.parse(snapshot));
    }
  });

  it("requires a unique nonempty identifier per wire independent of its endpoints", () => {
    const base = board(note, second, target);
    for (const id of ["", input.id]) {
      const next = { ...base, edges: [input, { ...other, id }] };
      expect(canvasSchema.safeParse(next).success).toBe(false);
      expect(() => applyDelta(base, { v: 1, edges: { add: next.edges } })).toThrow();
    }
  });

  it("distinguishes endpoint pairs whose identifiers contain colons", () => {
    const base = board(note, { ...second, id: "a:b" }, target, { ...target, id: "b:target" });
    const edges = [
      { ...input, target: "b:target" },
      { ...other, source: "a:b" },
    ];
    expect(canvasSchema.safeParse({ ...base, edges }).success).toBe(true);
  });

  it.each([
    { v: 2 },
    { v: 1, unknown: true },
    { v: 1, items: { add: [note] } },
    { v: 1, items: { patch: [{ id: "a", set: { id: "renamed" } }] } },
    { v: 1, items: { patch: [{ id: "a", set: { typo: "wrong" } }] } },
    { v: 1, items: { patch: [{ id: "a", set: { text: "changed" }, unset: ["text"] }] } },
    { v: 1, items: { patch: [{ id: "a", set: { group: "missing" } }] } },
    { v: 1, items: { remove: ["a"], add: [note] } },
    { v: 1, items: { remove: ["a"] } },
    { v: 1, items: { order: ["a", "a"] } },
    { v: 1, items: { order: ["a", "unknown"] } },
    { v: 1, edges: { patch: [{ id: "missing", set: { strength: 0.3 } }] } },
    { v: 1, edges: { add: [{ ...input, source: "missing" }] } },
  ])("rejects invalid batch %# without partial edits", (delta) => {
    const base = { ...board(note, target), edges: [input] };
    const original = structuredClone(base);
    expect(() => applyDelta(base, delta)).toThrow();
    expect(base).toEqual(original);
  });
});

describe("server ordered canvas changes", () => {
  it("keeps independently added wires and concurrently edited wire properties", () => {
    const base = board(note, second, target);
    const first = { ...base, edges: [input] };
    const incoming = { ...base, edges: [other] };
    expect(mergeCanvas(base, incoming, first)).toMatchObject({
      document: { edges: [input, other] },
      conflicts: [],
    });
    const merged = mergeOrderedCanvas(
      first,
      { ...base, edges: [{ ...input, strength: 0.3 }] },
      { ...base, edges: [{ ...input, role: "subject" }] },
    );
    expect(merged.edges).toEqual([{ ...input, strength: 0.3, role: "subject" }]);
  });

  it("merges independent board and node settings even when previously unset", () => {
    const result = mergeCanvas(
      board(target),
      { ...board({ ...target, settings: { seed: 7 } }), settings: { autoCollect: true } },
      { ...board({ ...target, settings: { size: "1:1" } }), settings: { snap: true } },
    );
    expect(result.conflicts).toEqual([]);
    expect(result.document.items[0]).toMatchObject({ settings: { size: "1:1", seed: 7 } });
    expect(result.document.settings).toEqual({ snap: true, autoCollect: true });
  });

  it("resolves coupled geometry as one move or corner resize", () => {
    const local = board({ ...note, x: 50 });
    const remote = board({ ...note, y: 75, title: "peer" });
    expect(mergeOrderedCanvas(board(note), local, remote).items[0]).toMatchObject({
      x: 50,
      y: 0,
      title: "peer",
    });
    const resize = board({ ...note, y: 20, height: 160 });
    expect(
      mergeOrderedCanvas(board(note), resize, board({ ...note, width: 380 })).items[0],
    ).toMatchObject({ y: 20, width: 240, height: 160 });
  });

  it("preserves a local reorder alongside a remote append", () => {
    const merged = mergeOrderedCanvas(
      board(note, second),
      board(second, note),
      board(note, second, target),
    );
    expect(merged.items.map((item) => item.id)).toEqual(["b", "a", "target"]);
  });

  it("keeps deletions dominant and drops references to removed IDs", () => {
    const initial = board(note, frame, target);
    const next = { ...board({ ...note, group: frame.id }, frame, target), edges: [input] };
    const deleted = board(note);
    expect(mergeOrderedCanvas(initial, next, deleted).items).toEqual([note]);
    expect(mergeOrderedCanvas(initial, deleted, next).edges ?? []).toEqual([]);
    expect(mergeOrderedCanvas(initial, next, board(target)).items).toEqual([target]);
  });

  it("rejects conflicting frame nesting that would introduce a cycle", () => {
    const other = { ...frame, id: "other" };
    const base = board(frame, other);
    const local = board({ ...frame, group: other.id }, other);
    const remote = board(frame, { ...other, group: frame.id });
    expect(mergeCanvas(base, local, remote).conflicts).toContain("document structure");
    expect(() => mergeOrderedCanvas(base, local, remote)).toThrow(/circular nesting/);
  });
});

describe("selective history", () => {
  it("undoes saved changes except effects already replaced by a peer", () => {
    const mine = board({ ...note, x: 40, title: "new" });
    const peer = board({ ...note, x: 20, title: "new", text: "peer" });
    expect(rebaseHistory(mine, board(note), peer).items).toEqual([
      { ...note, x: 20, text: "peer" },
    ]);
  });

  it("does not resurrect deleted cards or edges", () => {
    const mine = { ...board({ ...note, x: 40 }, target), edges: [input] };
    const before = { ...board(note, target), edges: [input] };
    const peer = board(target);
    expect(rebaseHistory(mine, before, peer)).toEqual(peer);
  });

  it("preserves a peer's new dependency, but undoes an entirely local batch", () => {
    const local = board(note, target);
    const peer = { ...local, edges: [input] };
    expect(rebaseHistory(local, board(target), peer)).toEqual(peer);
    expect(rebaseHistory(peer, emptyCanvas(), peer)).toEqual(emptyCanvas());
  });
});
