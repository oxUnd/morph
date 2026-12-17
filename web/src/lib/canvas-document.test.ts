import { describe, expect, it } from "vitest";
import { type CanvasDocument, type CanvasItem, canvasSchema, emptyCanvas } from "./canvas";
import { invalidateCanvas, mergeCanvas } from "./canvas-document";
import { canvasPdf } from "./canvas-export";
import { workflowOrder } from "./canvas-tasks";

const note: CanvasItem = {
  id: "brief",
  kind: "note",
  text: "A warm palette",
  x: 0,
  y: 0,
  width: 280,
  height: 220,
};
const node: CanvasItem = {
  id: "image",
  kind: "generation",
  modality: "image",
  prompt: "Generate a poster",
  status: "completed",
  x: 320,
  y: 0,
  width: 280,
  height: 240,
};
const board: CanvasDocument = {
  ...emptyCanvas(),
  items: [note, node],
  edges: [{ id: "input", source: "brief", target: "image" }],
};

describe("canvas workflows and collaboration", () => {
  it("rejects cyclic, dangling and duplicate connections, and circular grouping", () => {
    const second = { ...node, id: "second" };
    expect(
      canvasSchema.safeParse({
        ...board,
        items: [node, second],
        edges: [
          { id: "a", source: "image", target: "second" },
          { id: "b", source: "second", target: "image" },
        ],
      }).success,
    ).toBe(false);
    expect(
      canvasSchema.safeParse({ ...board, edges: [{ id: "a", source: "missing", target: "image" }] })
        .success,
    ).toBe(false);
    expect(
      canvasSchema.safeParse({
        ...board,
        edges: [...(board.edges ?? []), { id: "another", source: "brief", target: "image" }],
      }).success,
    ).toBe(false);
    expect(canvasSchema.safeParse({ ...board, items: [{ ...note, group: "brief" }] }).success).toBe(
      false,
    );
    expect(
      canvasSchema.safeParse({
        ...board,
        edges: [{ id: "a", source: "brief", target: "image", type: "video" }],
      }).success,
    ).toBe(false);
  });

  it("orders dependencies and invalidates only content-dependent generation", () => {
    expect(workflowOrder(board, ["image"])).toEqual(["image"]);
    const moved = invalidateCanvas(board, { ...board, items: [{ ...note, x: 10 }, node] });
    expect(moved.items[1]).toEqual(node);
    const changed = invalidateCanvas(board, {
      ...board,
      items: [{ ...note, text: "A cool palette" }, node],
    });
    expect(changed.items[1]).toEqual(expect.objectContaining({ status: "stale" }));
  });

  it("invalidates reordered inputs and descendants without affecting unrelated branches", () => {
    const first = { id: "first", source: "brief", target: "image" };
    const second = { id: "second", source: "style", target: "image" };
    const separate = { id: "unrelated", source: "style", target: "other" };
    const downstream = { id: "next", source: "image", target: "video" };
    const document = {
      ...board,
      items: [
        note,
        { ...note, id: "style" },
        node,
        { ...node, id: "video" },
        { ...node, id: "other" },
      ],
      edges: [first, separate, second, downstream],
    };
    const interleaved = invalidateCanvas(document, {
      ...document,
      edges: [separate, first, second, downstream],
    });
    expect(interleaved.items).toEqual(document.items);
    const reordered = invalidateCanvas(document, {
      ...document,
      edges: [second, separate, first, downstream],
    });
    expect(reordered.items.slice(2)).toMatchObject([
      { status: "stale" },
      { status: "stale" },
      { status: "completed" },
    ]);
  });

  it("merges concurrent independent edits, including different properties of one item", () => {
    const local = { ...board, items: [{ ...note, x: 50 }, node] };
    const remote = {
      ...board,
      items: [
        { ...note, text: "Changed by collaborator" },
        { ...node, y: 100 },
      ],
    };
    const merged = mergeCanvas(board, local, remote);
    expect(merged.conflicts).toEqual([]);
    expect(merged.document.items[0]).toEqual(
      expect.objectContaining({ x: 50, text: "Changed by collaborator" }),
    );
    expect(merged.document.items[1].y).toBe(100);
  });

  it("identifies conflicting writes and deletion versus edit without silently overwriting", () => {
    const local = { ...board, items: [{ ...note, x: 10 }, node] };
    const remote = { ...board, items: [{ ...note, x: 20 }, node] };
    expect(mergeCanvas(board, local, remote).conflicts).toEqual(["brief.x"]);
    expect(mergeCanvas(board, local, remote, true).document.items[0].x).toBe(10);
    expect(mergeCanvas(board, local, { ...board, items: [node], edges: [] }).conflicts).toContain(
      "brief",
    );
  });

  it("writes a PDF with exact cross-reference offsets and the requested page dimensions", async () => {
    const blob = canvasPdf(new Uint8Array([255, 216, 255, 217]), 800, 600);
    const text = await blob.text();
    expect(blob.type).toBe("application/pdf");
    expect(text).toContain("/MediaBox [0 0 800 600]");
    const bytes = new Uint8Array(await blob.arrayBuffer());
    const xref = Number(/startxref\n(\d+)/.exec(text)?.[1]);
    expect(new TextDecoder().decode(bytes.slice(xref, xref + 4))).toBe("xref");
    const offsets = text
      .slice(text.indexOf("xref\n0 6\n"))
      .split("\n")
      .slice(3, 8)
      .map((line) => Number(line.slice(0, 10)));
    offsets.forEach((offset, index) => {
      expect(new TextDecoder().decode(bytes.slice(offset, offset + 7))).toBe(`${index + 1} 0 obj`);
    });
  });
});
