import { describe, expect, it } from "vitest";
import { type CanvasDocument, type CanvasItem, emptyCanvas } from "./canvas";
import { canvasBranchIds } from "./canvas-graph";

function node(id: string): CanvasItem {
  return {
    id,
    kind: "generation",
    modality: "text",
    prompt: id,
    x: 0,
    y: 0,
    width: 280,
    height: 220,
  };
}

describe("canvas branch focus", () => {
  it("includes the chosen branch's inputs and descendants without siblings sharing an input", () => {
    const document: CanvasDocument = {
      ...emptyCanvas(),
      items: [node("input"), node("chosen"), node("sibling"), node("result")],
      edges: [
        { id: "chosen-input", source: "input", target: "chosen" },
        { id: "sibling-input", source: "input", target: "sibling" },
        { id: "output", source: "chosen", target: "result" },
      ],
    };
    expect(canvasBranchIds(document, ["chosen"])).toEqual(["input", "chosen", "result"]);
    expect(document.items).toHaveLength(4);
  });
  it("expands nested frames and retains containing frames without exposing unrelated siblings", () => {
    const document: CanvasDocument = {
      ...emptyCanvas(),
      items: [
        { id: "outer", kind: "frame", title: "Outer", x: 0, y: 0, width: 800, height: 600 },
        {
          id: "inner",
          kind: "frame",
          title: "Inner",
          group: "outer",
          x: 0,
          y: 0,
          width: 600,
          height: 500,
        },
        { ...node("chosen"), group: "inner" },
        { ...node("sibling"), group: "outer" },
        node("other"),
      ],
    };
    expect(canvasBranchIds(document, ["inner"])).toEqual(["outer", "inner", "chosen"]);
    expect(canvasBranchIds(document, ["chosen"])).toEqual(["outer", "inner", "chosen"]);
    expect(canvasBranchIds(document, [])).toEqual([]);
  });
});
