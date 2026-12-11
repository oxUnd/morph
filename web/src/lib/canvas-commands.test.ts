import { describe, expect, it } from "vitest";
import { type CanvasDocument, type CanvasItem, canvasSchema, emptyCanvas } from "./canvas";
import { duplicateCanvasItems, groupCanvasItems } from "./canvas-commands";

const note: CanvasItem = {
  id: "brief",
  kind: "note",
  text: "A warm palette",
  x: 0,
  y: 0,
  width: 280,
  height: 220,
};

describe("canvas selection commands", () => {
  it("duplicates a frame and its connected contents with independent IDs and nearby positions", () => {
    const document: CanvasDocument = {
      ...emptyCanvas(),
      items: [
        { id: "frame", kind: "frame", title: "Direction", x: -24, y: -48, width: 700, height: 400 },
        { ...note, group: "frame" },
        {
          id: "image",
          kind: "generation",
          modality: "image",
          prompt: "Poster",
          group: "frame",
          x: 320,
          y: 0,
          width: 280,
          height: 240,
          status: "completed",
          fingerprint: "old",
          run_turn_id: "old-turn",
        },
      ],
      edges: [{ id: "input", source: "brief", target: "image", type: "text" }],
    };
    const copy = duplicateCanvasItems(document, ["frame"]);
    expect(copy.items.slice(0, 3)).toEqual(canvasSchema.parse(document).items);
    expect(document.items[2]).not.toHaveProperty("versions");
    expect(copy.items).toHaveLength(6);
    expect(new Set(copy.items.map((item) => item.id)).size).toBe(6);
    expect(copy.items[4].group).toBe(copy.items[3].id);
    expect(copy.items[5].group).toBe(copy.items[3].id);
    expect(copy.items[4].x).toBe(32);
    expect(copy.items[5]).toEqual(expect.objectContaining({ status: "stale" }));
    expect(copy.items[5].kind === "generation" && copy.items[5].fingerprint).toBeUndefined();
    expect(copy.edges?.[1]).toEqual(
      expect.objectContaining({ source: copy.items[4].id, target: copy.items[5].id }),
    );
  });

  it("groups the selection without changing its content or coordinates", () => {
    const document = { ...emptyCanvas(), items: [note, { ...note, id: "other", x: 320 }] };
    const grouped = groupCanvasItems(document, ["brief", "other"]);
    expect(grouped.document.items[0]).toEqual({ ...note, group: grouped.id });
    expect(grouped.document.items[2]).toEqual(
      expect.objectContaining({ id: grouped.id, kind: "frame", width: 648, height: 292 }),
    );
    expect(document.items[0]).toEqual(note);
  });

  it("retains external inputs when duplicating one generation step", () => {
    const node: CanvasItem = {
      id: "image",
      kind: "generation",
      modality: "image",
      prompt: "Poster",
      x: 320,
      y: 0,
      width: 280,
      height: 240,
    };
    const document: CanvasDocument = {
      ...emptyCanvas(),
      items: [note, node],
      edges: [{ id: "input", source: note.id, target: node.id, type: "text" }],
    };
    const copy = duplicateCanvasItems(document, [node.id]);
    expect(copy.edges?.[1]).toEqual(
      expect.objectContaining({ source: note.id, target: copy.items[2].id }),
    );
    expect(copy.items[0]).toEqual(note);
  });

  it("rejects a duplication exceeding the board limit without modifying the source", () => {
    const document = {
      ...emptyCanvas(),
      items: Array.from({ length: 300 }, (_, index) => ({ ...note, id: `note-${index}` })),
    };
    expect(() => duplicateCanvasItems(document, ["note-0"])).toThrow("300 items");
    expect(document.items).toHaveLength(300);
  });
});
