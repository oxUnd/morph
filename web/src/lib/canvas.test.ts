import { describe, expect, it } from "vitest";
import {
  arrangeCanvas,
  arrangeItems,
  bounds,
  type CanvasItem,
  canvasFile,
  canvasSchema,
  containCanvas,
  emptyCanvas,
  fitCanvas,
  intersects,
  revealCanvasRect,
  toCanvas,
  zoomAt,
} from "./canvas";

describe("canvas geometry and persisted data", () => {
  it("keeps the point under the cursor fixed when zooming and clamps zoom", () => {
    const view = { x: -120, y: 85, zoom: 0.8 };
    const cursor = { x: 421, y: 223 };
    expect(toCanvas(cursor, zoomAt(view, 1.6, cursor))).toEqual(toCanvas(cursor, view));
    expect(zoomAt(view, 100, cursor).zoom).toBe(3);
    expect(zoomAt(view, 0, cursor).zoom).toBe(0.15);
  });

  it("only pans clipped targets and only shrinks layouts that cannot fit", () => {
    const view = { x: 10, y: 15, zoom: 0.8 };
    const pane = { width: 600, height: 400 };
    const card = { x: 50, y: 0, width: 250, height: 120 };
    expect(revealCanvasRect(view, card, pane)).toBe(view);
    expect(revealCanvasRect(view, { ...card, x: 1000 }, pane)).toEqual({
      x: -416,
      y: 15,
      zoom: 0.8,
    });
    expect(containCanvas(view, [card], pane)).toBe(view);
    expect(containCanvas(view, [{ ...card, x: 1000 }], pane).zoom).toBe(0.8);
    expect(containCanvas(view, [{ ...card, width: 1200 }], pane).zoom).toBeCloseTo(0.42);
  });

  it("fits negative world coordinates and empty boards", () => {
    const item = { x: -500, y: -300, width: 800, height: 600 };
    const view = fitCanvas([item], { width: 900, height: 700 });
    expect(item.x * view.zoom + view.x).toBeGreaterThanOrEqual(48);
    expect((item.y + item.height) * view.zoom + view.y).toBeLessThanOrEqual(652);
    expect(fitCanvas([], { width: 900, height: 700 }).zoom).toBe(1);
    expect(bounds([])).toBeNull();
    expect(intersects(item, { x: -400, y: -250, width: 1, height: 1 })).toBe(true);
    expect(intersects(item, { x: 301, y: 0, width: 1, height: 1 })).toBe(false);
  });

  it("arranges mixed sized items without overlaps", () => {
    const items = Array.from({ length: 7 }, (_, index) => ({
      id: `${index}`,
      kind: "note" as const,
      text: "Brief",
      x: -50,
      y: 200,
      width: 200 + index * 50,
      height: 160 + index * 20,
    }));
    const arranged = arrangeItems(items);
    for (const [index, item] of arranged.entries())
      for (const other of arranged.slice(index + 1)) expect(intersects(item, other)).toBe(false);
    expect(bounds(arranged)?.x).toBe(-50);
  });

  it("rejects unsupported documents and unsafe geometry before editing", () => {
    expect(canvasSchema.safeParse({ ...emptyCanvas(), version: 2 }).success).toBe(false);
    expect(
      canvasSchema.safeParse({
        ...emptyCanvas(),
        items: [{ id: "a", kind: "note", text: "", x: Infinity, y: 0, width: 280, height: 220 }],
      }).success,
    ).toBe(false);
  });

  it("arranges frames as units without separating children or moving locked cards", () => {
    const frame: CanvasItem = {
      id: "frame",
      kind: "frame",
      title: "Workflow",
      x: 500,
      y: 500,
      width: 600,
      height: 500,
    };
    const child: CanvasItem = {
      id: "child",
      kind: "note",
      text: "Brief",
      group: "frame",
      x: 520,
      y: 548,
      width: 280,
      height: 220,
    };
    const other: CanvasItem = { ...child, id: "other", group: undefined, x: 0, y: 0 };
    const locked: CanvasItem = { ...other, id: "locked", locked: true, x: -100, y: 700 };
    const moved = arrangeCanvas([frame, child, other, locked], []);
    expect(moved[1].x - moved[0].x).toBe(20);
    expect(moved[1].y - moved[0].y).toBe(48);
    expect(moved[0].x).not.toBe(frame.x);
    expect(moved[3]).toEqual(locked);
  });

  it("bounds the UTF-8 JSON body below the server request limit", () => {
    const items = Array.from({ length: 150 }, (_, index) => ({
      id: `note-${index}`,
      kind: "note",
      text: "界".repeat(20_000),
      x: 0,
      y: 0,
      width: 280,
      height: 220,
    }));
    const parsed = canvasSchema.safeParse({ ...emptyCanvas(), items });
    expect(parsed.success).toBe(false);
    if (!parsed.success) expect(parsed.error.issues[0].message).toContain("8 MiB");
  });

  it("persists provenance without expiring stream URLs", () => {
    const file = canvasFile({
      root: "output",
      path: "art.png",
      name: "art.png",
      type: "file",
      mime: "image/png",
      size_bytes: 123,
      modified_at: 1,
      stream_url: "/signed-preview",
      generation: { prompt: "Private prompt" },
    });
    expect(file.path).toBe("art.png");
    expect(file).not.toHaveProperty("stream_url");
    expect(file.generation?.prompt).toBe("Private prompt");
  });
});
