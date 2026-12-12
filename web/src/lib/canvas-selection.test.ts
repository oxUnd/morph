import { describe, expect, it } from "vitest";
import { type CanvasDocument, type CanvasItem, emptyCanvas } from "./canvas";
import { canvasRunScope, canvasRunSelection, canvasSelectionContext } from "./canvas-selection";
import type { ManagedFile } from "./files";

const geometry = { x: 0, y: 0, width: 360, height: 440 };
const file: ManagedFile & { type: "file" } = {
  root: "output",
  path: "chosen.png",
  name: "chosen.png",
  type: "file",
  mime: "image/png",
  size_bytes: 10,
  modified_at: 1,
  artifact: "asset-chosen",
};
const step = (id: string, group?: string): Extract<CanvasItem, { kind: "generation" }> => ({
  ...geometry,
  id,
  group,
  kind: "generation",
  modality: "text",
  prompt: "Create",
});
const board = (items: CanvasItem[]): CanvasDocument => ({ ...emptyCanvas(), items });

describe("canvas selection boundaries", () => {
  it("expands nested frames once and never promotes reference-only selections to all steps", () => {
    const document = board([
      { ...geometry, id: "frame", kind: "frame", title: "Chapter" },
      { ...geometry, id: "nested", kind: "frame", title: "Scene", group: "frame" },
      step("inside", "nested"),
      step("other-inside", "frame"),
      step("outside"),
      { ...geometry, id: "note", kind: "note", text: "Brief" },
      { ...geometry, id: "file", kind: "file", file },
    ]);
    expect(canvasRunSelection(document, ["frame", "nested", "inside"])).toEqual([
      "inside",
      "other-inside",
    ]);
    expect(canvasRunSelection(document, ["note", "file"])).toEqual([]);
    expect(canvasRunSelection(document, ["removed"])).toEqual([]);
    expect(canvasRunSelection(document, [])).toEqual([]);
  });
  it("previews only connected dependencies without claiming that they will be reused", () => {
    const document = {
      ...board([step("upstream"), step("target"), step("unrelated")]),
      edges: [{ id: "connection", source: "upstream", target: "target" }],
    };
    const scope = canvasRunScope(document, ["target"]);
    expect(scope.targets.map((item) => item.id)).toEqual(["target"]);
    expect(scope.dependencies.map((item) => item.id)).toEqual(["upstream"]);
  });
  it("preserves exact current Markdown and identity for two identically named results", () => {
    const first = {
      ...step("first"),
      kind: "generation" as const,
      modality: "text" as const,
      title: "Same title",
      active_version: "first-current",
      versions: [{ id: "first-current", text: "Unselected", prompt: "Create", created_at: 1 }],
    };
    const markdown = "# Selected\n\n**Original Markdown**";
    const selected = {
      ...first,
      id: "selected",
      active_version: "selected-old",
      versions: [
        { id: "selected-old", text: markdown, prompt: "Original", created_at: 1 },
        { id: "selected-new", text: "Other result", prompt: "Changed", created_at: 2 },
      ],
    };
    const context = canvasSelectionContext(board([first, selected]), [selected]);
    expect(context.notes).toContain(markdown);
    expect(context.notes).not.toContain("Other result");
    expect(context.context).toContain('"node_id": "selected"');
    expect(context.context).toContain('"version_id": "selected-old"');
    expect(context.context).not.toContain('"node_id": "first"');
    expect(context.context).toContain("reference inputs only");
    expect(context.files).toEqual([]);
  });
  it("resolves the selected image version rather than the newest output, deduplicating aliases", () => {
    const chosen: CanvasItem = { ...geometry, id: "chosen-file", kind: "file", file };
    const newest: CanvasItem = {
      ...chosen,
      id: "newest-file",
      file: { ...file, artifact: "asset-newest", path: "newest.png" },
    };
    const generation: CanvasItem = {
      ...geometry,
      id: "image",
      kind: "generation",
      modality: "image",
      prompt: "Create",
      active_version: "chosen-version",
      versions: [
        { id: "chosen-version", file_id: chosen.id, prompt: "First", created_at: 1 },
        { id: "newest-version", file_id: newest.id, prompt: "Second", created_at: 2 },
      ],
    };
    const context = canvasSelectionContext(board([generation, chosen, newest]), [
      generation,
      chosen,
    ]);
    expect(context.files).toEqual([file]);
    expect(context.context).toContain('"version_id": "chosen-version"');
    expect(context.context).toContain('"file_id": "chosen-file"');
    expect(context.context).not.toContain("newest.png");
    expect(context.notes).toBe("");
  });
  it("expands frame references but rejects unavailable generated results before changing a draft", () => {
    const frame: CanvasItem = { ...geometry, id: "frame", kind: "frame", title: "Selected frame" };
    const note: CanvasItem = {
      ...geometry,
      id: "note",
      kind: "note",
      text: "# Brief",
      group: frame.id,
    };
    const outside: CanvasItem = { ...geometry, id: "outside", kind: "note", text: "Leave out" };
    const context = canvasSelectionContext(board([frame, note, outside]), [frame]);
    expect(context.notes).toContain(note.text);
    expect(context.notes).not.toContain(outside.text);
    expect(() => canvasSelectionContext(board([frame]), [frame])).toThrow(
      "This selection has no notes, files or available results",
    );
    const unavailable: CanvasItem = {
      ...geometry,
      id: "missing",
      title: "Missing image",
      kind: "generation",
      modality: "image",
      prompt: "Create",
      active_version: "gone",
      versions: [{ id: "gone", file_id: "removed-file", prompt: "Create", created_at: 1 }],
    };
    expect(() => canvasSelectionContext(board([note, unavailable]), [note, unavailable])).toThrow(
      "The selected result for Missing image is unavailable",
    );
    expect(() => canvasSelectionContext(board([step("pending")]), [step("pending")])).toThrow(
      "Choose an available result",
    );
  });
  it("identifies a final text version passed as a note without substituting the current version", () => {
    const generation: CanvasItem = {
      ...geometry,
      id: "text",
      kind: "generation",
      modality: "text",
      prompt: "Create",
      active_version: "current",
      final_version: "final",
      versions: [
        { id: "final", text: "# Final", prompt: "First", created_at: 1 },
        { id: "current", text: "# Current", prompt: "Second", created_at: 2 },
      ],
    };
    const context = canvasSelectionContext(board([generation]), [
      { ...geometry, id: generation.id, kind: "note", text: "# Final" },
    ]);
    expect(context.notes).toContain("# Final");
    expect(context.notes).not.toContain("# Current");
    expect(context.context).toContain('"version_id": "final"');
  });
});
