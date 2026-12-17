import { afterEach, describe, expect, it, vi } from "vitest";
import { layoutCanvasGraph } from "../../../src/canvas/layout.js";
import dagre from "../../../vendor/dagre/dagre.esm.js";
import { type CanvasDocument, type CanvasItem, emptyCanvas } from "./canvas";
import { canvasLayoutConnections } from "./canvas-creative";
import { tidyCanvas } from "./canvas-layout";
import { computeCanvasLayout } from "./canvas-layout-engine";
import type { CanvasStore } from "./canvas-store";

afterEach(() => {
  vi.unstubAllGlobals();
  vi.useRealTimers();
});

const node = (id: string, x: number, y: number): Extract<CanvasItem, { kind: "generation" }> => ({
  id,
  kind: "generation",
  modality: "text",
  prompt: id,
  x,
  y,
  width: 280,
  height: 220,
  status: "completed",
  versions: [{ id: "v", text: `# ${id}`, prompt: id, created_at: 1 }],
});
function apply(board: CanvasDocument, positions: { id: string; x: number; y: number }[]) {
  return board.items.map((item) => ({
    ...item,
    ...positions.find((position) => position.id === item.id),
  }));
}
describe("dependency layout", () => {
  it("keeps equivalent pages in document order and accepts explicit reading order", () => {
    const board: CanvasDocument = {
      ...emptyCanvas(),
      items: [node("z", 0, 0), node("a", 0, 0), node("m", 0, 0), node("sink", 0, 0)],
      edges: ["z", "a", "m"].map((source, index) => ({
        id: `edge-${3 - index}`,
        source,
        target: "sink",
      })),
    };
    const ordered = (positions: { id: string; x: number; y: number }[]) =>
      apply(board, positions)
        .filter((item) => item.id !== "sink")
        .sort((left, right) => left.y - right.y)
        .map((item) => item.id);
    expect(ordered(computeCanvasLayout(board, []).positions)).toEqual(["z", "a", "m"]);
    expect(ordered(computeCanvasLayout(board, ["m", "a", "z", "sink"]).positions)).toEqual([
      "m",
      "a",
      "z",
    ]);
  });

  it("rejects a stale worker result and terminates the worker without applying it", async () => {
    let worker:
      | { onmessage: ((event: MessageEvent) => void) | null; terminate: () => void }
      | undefined;
    const terminate = vi.fn();
    vi.stubGlobal(
      "Worker",
      class {
        onmessage: ((event: MessageEvent) => void) | null = null;
        onerror: (() => void) | null = null;
        terminate = terminate;
        postMessage = vi.fn();
        constructor() {
          worker = this;
        }
      },
    );
    let board = { ...emptyCanvas(), items: [node("a", 0, 0)] };
    const edit = vi.fn();
    const store = { getSnapshot: () => ({ document: board }), edit } as unknown as CanvasStore;
    const pending = tidyCanvas(store, []);
    board = { ...board, items: [node("a", 200, 0)] };
    worker?.onmessage?.(
      new MessageEvent("message", { data: { result: { positions: [{ id: "a", x: 0, y: 0 }] } } }),
    );
    await expect(pending).rejects.toThrow(/changed while arranging/);
    expect(edit).not.toHaveBeenCalled();
    expect(terminate).toHaveBeenCalledOnce();
  });

  it("eliminates a crossed pair, preserves content, and repeats deterministically", () => {
    const board: CanvasDocument = {
      ...emptyCanvas(),
      items: [node("a", 0, 0), node("b", 0, 300), node("c", 700, 0), node("d", 700, 300)],
      edges: [
        { id: "ad", source: "a", target: "d" },
        { id: "bc", source: "b", target: "c" },
      ],
    };
    const original = JSON.stringify(board);
    const result = computeCanvasLayout(board, []);
    const items = apply(board, result.positions);
    const [a, b, c, d] = items;
    expect(a.x + a.width).toBeLessThan(d.x);
    expect(b.x + b.width).toBeLessThan(c.x);
    expect((a.y - b.y) * (d.y - c.y)).toBeGreaterThan(0);
    expect(computeCanvasLayout({ ...board, items }, []).positions).toEqual([]);
    expect(JSON.stringify(board)).toBe(original);
  });

  it("moves groups as units, skips locked/running groups, and avoids fixed obstacles", () => {
    const board: CanvasDocument = {
      ...emptyCanvas(),
      items: [
        { id: "frame", kind: "frame", title: "Group", x: 0, y: 0, width: 600, height: 400 },
        { ...node("child", 30, 50), group: "frame" },
        { ...node("fixed", 0, 0), locked: true },
        { ...node("running", 1000, 1000), status: "running" },
        { ...node("far", 90000, 0), locked: true },
        node("target", 0, 0),
      ],
      edges: [{ id: "edge", source: "child", target: "target" }],
    };
    const result = computeCanvasLayout(board, []);
    const [frame, child, fixed, running, , target] = apply(board, result.positions);
    expect(result.skipped_count).toBe(3);
    expect([child.x - frame.x, child.y - frame.y]).toEqual([30, 50]);
    expect(fixed).toEqual(board.items[2]);
    expect(running).toEqual(board.items[3]);
    expect(frame.x).toBeGreaterThan(fixed.x + fixed.width);
    expect(frame.x).toBeLessThan(1000);
    expect(target.x).toBeGreaterThan(frame.x + frame.width);
    expect(computeCanvasLayout(board, ["running"]).positions).toEqual([]);
  });

  it("lays out only the requested selection, supports downward flow, and resolves hidden versions", () => {
    const asset: CanvasItem = {
      id: "asset",
      kind: "file",
      x: 0,
      y: 0,
      width: 280,
      height: 220,
      file: {
        root: "output",
        path: "image.png",
        name: "image.png",
        type: "file",
        mime: "image/png",
        modified_at: 1,
        size_bytes: 4,
      },
    };
    const owner: CanvasItem = {
      ...node("owner", 800, 800),
      versions: [{ id: "v", file_id: "asset", prompt: "Image", created_at: 1 }],
    };
    const board: CanvasDocument = {
      ...emptyCanvas(),
      items: [owner, asset, node("target", 0, 0), node("untouched", -5000, -5000)],
      edges: [{ id: "edge", source: "asset", target: "target" }],
    };
    const result = layoutCanvasGraph(
      board,
      { node_ids: ["asset", "target"], direction: "down" },
      dagre,
    );
    const [original, hidden, target, untouched] = apply(board, result.positions);
    expect(original.y + original.height).toBeLessThan(target.y);
    expect(hidden).toEqual(asset);
    expect(untouched).toEqual(board.items[3]);
    expect(() => layoutCanvasGraph(board, { node_ids: ["missing"] }, dagre)).toThrow(
      /no longer exists/,
    );
  });

  it.each([
    ["left", -1000, 0, 0, 110],
    ["right", 1000, 0, 280, 110],
    ["top", 0, -1000, 140, 0],
    ["bottom", 0, 1000, 140, 220],
  ] as const)("shares one input and one output on the %s side", (side, dx, dy, midX, midY) => {
    const hub = node("hub", 0, 0);
    const neighbors = [-450, -150, 150, 450].map((cross, index) =>
      node(`card-${index}`, dx || cross, dy || cross),
    );
    const items = [hub, ...neighbors];
    const incoming = neighbors.map(({ id }) => ({ id, source: id, target: hub.id }));
    const outgoing = neighbors.map(({ id }) => ({ id, source: hub.id, target: id }));
    const layout = (edges: typeof incoming) =>
      canvasLayoutConnections({ ...emptyCanvas(), items, edges }, items);
    for (const edge of layout(incoming)) {
      expect(edge).toMatchObject({ targetSide: side, endX: midX, endY: midY });
    }
    for (const edge of layout(outgoing)) {
      expect(edge).toMatchObject({ sourceSide: side, x: midX, y: midY });
    }
    const both = [incoming[0], outgoing[1], incoming[2], outgoing[3]];
    const mixed = layout(both);
    expect(mixed).toHaveLength(4);
    expect(layout([...both].reverse())).toEqual([...mixed].reverse());
    expect(mixed[0].arrow).toBeTruthy();
    expect(mixed[2].arrow).toBe(mixed[0].arrow);
    expect(mixed[3]).toMatchObject({ x: mixed[1].x, y: mixed[1].y });
    expect(dx ? mixed[0].endY : mixed[0].endX).toBeLessThan(dx ? mixed[1].y : mixed[1].x);
  });

  it("joins storyboard paths at one arrow sized for the tightest input gap", () => {
    const target = node("video", 0, 0);
    const sources = Array.from({ length: 19 }, (_, index) =>
      node(`shot-${index}`, (index - 9) * 320, index === 9 ? -230 : -5000),
    );
    const board = {
      ...emptyCanvas(),
      items: [...sources, target],
      edges: sources.map(({ id }) => ({ id, source: id, target: target.id })),
    };
    const edges = canvasLayoutConnections(board, board.items);
    expect(new Set(edges.map((edge) => edge.path)).size).toBe(sources.length);
    for (const edge of edges) {
      expect(edge.arrow).toBe("140,0 137.5,-5 142.5,-5");
      expect(edge.path.endsWith("L140 -5")).toBe(true);
      expect(edge.hitPath.endsWith("L140 0")).toBe(true);
    }
  });

  it("reserves image aspect ratios and controls without changing stored sizes", () => {
    const image: CanvasItem = {
      ...node("image", 0, 0),
      versions: [{ id: "v", file_id: "asset", prompt: "Image", created_at: 1 }],
    };
    const asset: CanvasItem = {
      id: "asset",
      kind: "file",
      x: 0,
      y: 0,
      width: 280,
      height: 240,
      file: {
        root: "output",
        path: "image.png",
        name: "image.png",
        type: "file",
        mime: "image/png",
        modified_at: 1,
        size_bytes: 4,
      },
    };
    const board: CanvasDocument = {
      ...emptyCanvas(),
      items: [node("reference", 0, 0), image, asset, node("next", 0, 0)],
      edges: [
        { id: "a", source: "reference", target: "image" },
        { id: "b", source: "reference", target: "next" },
      ],
    };
    const result = layoutCanvasGraph(
      board,
      { image_sizes: { asset: { width: 100, height: 500 } } },
      dagre,
    );
    const [, picture, , next] = apply(board, result.positions);
    const large = picture.y < next.y ? picture : next;
    const small = picture.y < next.y ? next : picture;
    expect(small.y).toBeGreaterThanOrEqual(large.y + (large.id === "image" ? 1800 : 220) + 64);
    expect(picture.height).toBe(220);
  });
});
