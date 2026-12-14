import { describe, expect, it } from "vitest";
import { type CanvasItem, canvasSchema, emptyCanvas } from "./canvas";
import { arrangeFrame, type Frame, guideMove, reflowDrop, visibleLayout } from "./canvas-frames";
import { tileRect } from "./canvas-sheets";
import { createLinked, wireDocument } from "./canvas-wiring";

const frame: Frame = {
  id: "box",
  kind: "frame",
  title: "Shots",
  x: 0,
  y: 0,
  width: 720,
  height: 560,
};
const note: CanvasItem = {
  kind: "note",
  text: "text",
  id: "note",
  width: 280,
  height: 180,
  x: 80,
  y: 88,
};
const other = { ...note, id: "other", x: 110, y: 281 };
const doc = { ...emptyCanvas(), items: [frame, note, other] };
describe("canvas frame layouts", () => {
  it("adopts old enclosed notes on explicit arrangement and leaves unrelated groups alone", () => {
    const items = [...doc.items, { ...other, id: "foreign", group: "elsewhere" }];
    const result = arrangeFrame(items, items, frame, "column");
    expect(result[0]).toMatchObject({ width: 328, height: 456, arrangement: "column" });
    expect(result[1]).toMatchObject({ x: 24, y: 48, group: "box" });
    expect(result[2]).toMatchObject({ x: 24, y: 252, group: "box" });
    expect(result[3]).toEqual(items[3]);
    expect(arrangeFrame(items, items, frame, "fit")[0]).toMatchObject({
      x: 56,
      y: 40,
      width: 358,
      height: 445,
    });
  });
  it("retains a folded numbered board through JSON reload and swaps siblings on drop", () => {
    const items = arrangeFrame(doc.items, doc.items, frame, "storyboard", 2);
    const next = reflowDrop(
      items,
      items.map((i) => (i.id === "note" ? { ...i, x: 328 } : i)),
      items,
      new Set(["note"]),
    );
    expect(next[1].x).toBe(328);
    expect(next[2].x).toBe(24);
    const loaded = canvasSchema.parse({
      ...doc,
      items: [{ ...next[0], collapsed: true }, ...next.slice(1)],
    });
    expect(visibleLayout(loaded.items)).toEqual([
      expect.objectContaining({ height: 30, columns: 2, arrangement: "storyboard" }),
    ]);
    expect(loaded.items).toHaveLength(3);
  });
  it("rejects locked members or oversized layouts", () => {
    expect(() =>
      arrangeFrame(doc.items, [{ ...note, group: frame.id, locked: true }], frame, "row"),
    ).toThrow(/unlocked/);
    expect(() =>
      arrangeFrame(doc.items, [{ ...note, width: 2400, group: frame.id }], frame, "row"),
    ).toThrow(/limits/);
  });
  it("aligns within five screen pixels", () => {
    expect(guideMove(note, [other], { x: 28, y: 0 }, 2).x.shift).toBe(30);
    expect(guideMove(note, [other], { x: 28, y: 0 }, 3).x.shift).toBe(28);
  });
  it("partitions every source pixel exactly once", () => {
    const tiles = Array.from({ length: 9 }, (_, i) => tileRect(101, 79, 3, 3, i));
    expect(tiles.reduce((total, t) => total + t.width * t.height, 0)).toBe(101 * 79);
    expect(tiles[8].x + tiles[8].width).toBe(101);
    expect(tiles[8].y + tiles[8].height).toBe(79);
  });
});
describe("canvas connections", () => {
  it("connects multiple sources and inserts one step without losing original edge intent", () => {
    const first = createLinked(doc, [note.id, other.id], "image", { x: 1000, y: 0 }, []);
    expect(first.document.edges).toHaveLength(2);
    const edge = first.document.edges?.[0];
    if (!edge) throw new Error("missing edge");
    edge.role = "style";
    edge.strength = 0.7;
    const next = createLinked(first.document, [note.id], "text", { x: 500, y: 0 }, [], edge.id);
    expect(next.document.edges).toContainEqual({ ...edge, source: next.id });
    expect(next.document.edges).toHaveLength(3);
  });
  it("rejects loops, duplicates, non-generation targets and busy nodes", () => {
    const a = createLinked(doc, [note.id], "text", note, []);
    const b = createLinked(a.document, [a.id], "video", other, []);
    const add = (source: string, target: string, blocked: string[] = []) =>
      wireDocument(b.document, { ids: [source], reverse: false }, target, blocked);
    expect(() => add(b.id, a.id)).toThrow(/cycle/);
    expect(() => add(a.id, b.id)).toThrow();
    expect(() => add(a.id, note.id)).toThrow();
    expect(() => add(other.id, b.id, [b.id])).toThrow();
    expect(b.document.edges).toHaveLength(2);
  });
});
