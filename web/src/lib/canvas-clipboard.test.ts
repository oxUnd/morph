import { describe, expect, it, vi } from "vitest";
import { type CanvasDocument, type CanvasItem, canvasSchema } from "./canvas";
import {
  canvasFragment,
  clipboardFormats,
  pasteCanvasFragment,
  readCanvasClipboard,
  readCanvasFragment,
} from "./canvas-clipboard";
import { canvasBoardItems } from "./canvas-creative";

const note: CanvasItem = {
  id: "brief",
  kind: "note",
  text: "# Brief\n\n**Keep** Markdown",
  title: "Direction",
  x: 40,
  y: 80,
  width: 280,
  height: 220,
};
const media: CanvasItem = {
  id: "media",
  kind: "file",
  x: 90_000,
  y: 90_000,
  width: 280,
  height: 220,
  file: {
    root: "output",
    path: "scene.png",
    name: "scene.png",
    type: "file",
    mime: "image/png",
    size_bytes: 12,
    modified_at: 1,
  },
};
function board(items: CanvasItem[], edges: CanvasDocument["edges"] = []) {
  return canvasSchema.parse({ format: "morph.canvas", version: 1, items, edges });
}
const step: CanvasItem = {
  id: "step",
  kind: "generation",
  modality: "image",
  prompt: "Draw a rabbit",
  x: 500,
  y: 80,
  width: 280,
  height: 220,
  status: "running",
  run_turn_id: "old-turn",
  settings: { model_key: "seedream" },
  output_ids: [media.id],
  versions: [
    { id: "draft", file_id: media.id, prompt: "Old rabbit", created_at: 1, turn_id: "old-turn" },
  ],
  active_version: "draft",
  final_version: "draft",
};
const edge = { id: "ref", source: note.id, target: step.id, role: "style" as const, strength: 0.7 };
function fragment(document: CanvasDocument, selected: string[], upstream = false) {
  return canvasFragment(document, selected, "source", "http://localhost", upstream);
}

describe("canvas clipboard", () => {
  it("explains the native paste shortcut when browser clipboard permission is declined", async () => {
    vi.stubGlobal("navigator", {
      clipboard: { read: vi.fn().mockRejectedValue(new Error("Permission denied")) },
    });
    try {
      await expect(readCanvasClipboard()).rejects.toThrow("Cmd/Ctrl+V");
    } finally {
      vi.unstubAllGlobals();
    }
  });
  it("round trips through HTML clipboard fallback without rendering HTML or altering Markdown", () => {
    const value = fragment(board([note]), [note.id]);
    const formats = clipboardFormats(value);
    const decoded = readCanvasFragment({
      getData: (type) => (type === "text/html" ? `<html><body>${formats[type]}</body></html>` : ""),
    });
    expect(decoded).toEqual(value);
    expect(formats["text/plain"]).toBe(note.text);
    expect(
      readCanvasFragment({
        getData: (type) => (type === "text/plain" ? "Ordinary clipboard text" : ""),
      }),
    ).toBeNull();
    expect(() =>
      readCanvasFragment({
        getData: (type) => (type === "text/html" ? '<pre data-morph-canvas="%zz">' : ""),
      }),
    ).toThrow();
  });
  it("preserves group geometry and internal connections while assigning independent IDs", () => {
    const frame: CanvasItem = {
      id: "frame",
      kind: "frame",
      title: "Storyboard",
      x: 0,
      y: 0,
      width: 900,
      height: 400,
    };
    const source = board(
      [frame, { ...note, group: frame.id }, { ...step, group: frame.id }, media],
      [edge],
    );
    const original = structuredClone(source);
    const value = fragment(source, [frame.id]);
    const file = { ...media.file, root: "workspace" as const, path: "uploads/copied/scene.png" };
    const pasted = pasteCanvasFragment(board([note]), value, { x: 1200, y: 800 }, { media: file });
    const added = pasted.document.items.slice(1);
    const copiedFrame = added.find((item) => item.kind === "frame");
    const copiedNote = added.find((item) => item.kind === "note");
    const copiedStep = added.find((item) => item.kind === "generation");
    const copiedFile = added.find((item) => item.kind === "file");
    expect(copiedNote).toMatchObject({ x: 1240, y: 880, group: copiedFrame?.id, text: note.text });
    expect(copiedStep).toMatchObject({ x: 1700, y: 880, status: "stale", settings: step.settings });
    expect(copiedStep?.run_turn_id).toBeUndefined();
    expect(copiedStep?.versions?.[0].turn_id).toBeUndefined();
    expect(copiedStep?.active_version).toBe(copiedStep?.final_version);
    expect(copiedStep?.active_version).not.toBe("draft");
    expect(copiedFile?.file.path).toBe(file.path);
    expect(pasted.document.edges?.[0]).toMatchObject({
      source: copiedNote?.id,
      target: copiedStep?.id,
      role: "style",
      strength: 0.7,
    });
    expect(added.every((item) => !source.items.some((old) => old.id === item.id))).toBe(true);
    expect(source).toEqual(original);
  });
  it("freezes omitted upstream text and media and retains all versions without a running task", () => {
    const source = board([note, step, media], [edge]);
    const value = fragment(source, [step.id]);
    expect(value.references).toBe(1);
    expect(value.document.items.find((item) => item.kind === "note")?.text).toBe(note.text);
    expect(value.document.edges?.[0].source).not.toBe(note.id);
    expect(canvasBoardItems(value.document)).toHaveLength(2);
    const downstream = {
      ...step,
      id: "downstream",
      output_ids: [],
      versions: [],
      active_version: undefined,
      final_version: undefined,
    };
    const reference = fragment(
      board([step, media, downstream], [{ id: "input", source: step.id, target: downstream.id }]),
      [downstream.id],
    );
    expect(reference.document.items.filter((item) => item.kind === "generation")).toHaveLength(1);
    expect(reference.document.items.find((item) => item.kind === "file")?.pinned).toBe(true);
  });
  it("keeps long text reference snapshots complete, and offers upstream copy for unfinished dependencies", () => {
    const text: CanvasItem = {
      ...step,
      modality: "text",
      output_text: "a".repeat(65_000),
      output_ids: [],
      versions: [],
      active_version: undefined,
      final_version: undefined,
    };
    const downstream = { ...text, id: "next", output_text: undefined };
    const document = board(
      [text, downstream],
      [{ id: "input", source: text.id, target: downstream.id }],
    );
    const value = fragment(document, [downstream.id]);
    expect(
      value.document.items.flatMap((item) => (item.kind === "note" ? item.text : [])).join(""),
    ).toBe(text.output_text);
    expect(value.document.edges).toHaveLength(4);
    const unfinished = board([{ ...text, output_text: undefined }, downstream], document.edges);
    expect(() => fragment(unfinished, [downstream.id])).toThrow("upstream workflow");
    expect(fragment(unfinished, [downstream.id], true).document.items).toHaveLength(2);
  });
  it("clamps translation together at coordinate boundaries and rejects incomplete files and overfull boards", () => {
    const value = fragment(board([note, step, media], [edge]), [note.id, step.id]);
    const pasted = pasteCanvasFragment(
      board([]),
      value,
      { x: 100_000, y: -100_000 },
      { media: media.file },
    );
    expect(pasted.document.items[1].x - pasted.document.items[0].x).toBe(step.x - note.x);
    expect(() => pasteCanvasFragment(board([]), value, { x: 0, y: 0 }, {})).toThrow("unavailable");
    const full = board(
      Array.from({ length: 300 }, (_, index) => ({ ...note, id: `note-${index}` })),
    );
    expect(() => pasteCanvasFragment(full, value, { x: 0, y: 0 }, { media: media.file })).toThrow();
  });
});
