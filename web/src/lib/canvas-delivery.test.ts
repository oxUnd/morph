import { Blob as NodeBlob, File as NodeFile } from "node:buffer";
import { zipSync } from "fflate";
import { afterEach, describe, expect, it, vi } from "vitest";
import {
  type CanvasDocument,
  type CanvasItem,
  canvasObjectCount,
  canvasSchema,
  emptyCanvas,
} from "./canvas";
import { canvasLayoutConnections } from "./canvas-creative";
import { canvasExportItems, canvasPdfPages, exportCanvas } from "./canvas-export";
import { canvasPackage, importCanvasPackage } from "./canvas-package";

const file: Extract<CanvasItem, { kind: "file" }> = {
  id: "__proto__",
  kind: "file",
  x: 0,
  y: 0,
  width: 280,
  height: 240,
  file: {
    root: "output",
    path: "private/original.png",
    name: "original.png",
    type: "file",
    mime: "image/png",
    modified_at: 1,
    size_bytes: 4,
  },
};
afterEach(() => vi.unstubAllGlobals());

describe("canvas portable delivery", () => {
  it("exports the two leftward dependencies with one shared input arrow", async () => {
    vi.stubGlobal("Blob", NodeBlob);
    const context = vi.spyOn(HTMLCanvasElement.prototype, "getContext").mockReturnValue(null);
    const board: CanvasDocument = {
      ...emptyCanvas(),
      items: [
        { id: "source", kind: "note", text: "Reference", x: 600, y: 0, width: 280, height: 180 },
        { id: "extra", kind: "note", text: "Style", x: 600, y: 260, width: 280, height: 180 },
        {
          id: "target",
          kind: "generation",
          modality: "text",
          prompt: "Result",
          x: 0,
          y: 0,
          width: 360,
          height: 440,
        },
      ],
      edges: [
        { id: "edge", source: "source", target: "target" },
        { id: "style", source: "extra", target: "target" },
      ],
    };
    try {
      const svg = await exportCanvas(board, "svg", vi.fn());
      const markup = await svg.text();
      expect(markup).toContain('<path d="M600 90 C486 90,486 220,372 220 L368 220"');
      expect(markup).toContain('<path d="M600 350 C486 350,486 220,372 220 L368 220"');
      expect(markup.match(/<polygon /g)).toHaveLength(1);
      expect(markup).toContain('<polygon points="360,220 368,216 368,224"');
    } finally {
      context.mockRestore();
    }
  });

  it("packages actual bytes with integrity and rebinds every media reference on import", async () => {
    vi.stubGlobal("Blob", NodeBlob);
    vi.stubGlobal("File", NodeFile);
    const board = { ...emptyCanvas(), items: [file] };
    const archive = await canvasPackage(
      board,
      async () =>
        new NodeBlob([new Uint8Array([1, 2, 3, 4])], { type: "image/png" }) as unknown as Blob,
    );
    const uploaded = vi.fn(async (value: File) => {
      expect(Array.from(new Uint8Array(await value.arrayBuffer()))).toEqual([1, 2, 3, 4]);
      return {
        ...file.file,
        root: "workspace" as const,
        path: "uploads/new.png",
        artifact: undefined,
      };
    });
    const restored = await importCanvasPackage(
      new NodeFile([await archive.arrayBuffer()], "board.zip") as unknown as File,
      uploaded,
    );
    expect(uploaded).toHaveBeenCalledOnce();
    expect(restored.items[0]).toMatchObject({
      id: file.id,
      file: { root: "workspace", path: "uploads/new.png" },
    });
    expect(JSON.stringify(restored)).not.toContain("private/original.png");
  });

  it("rejects unlisted paths, missing media and corrupt bytes before uploading", async () => {
    vi.stubGlobal("File", NodeFile);
    const upload = vi.fn();
    const manifest = {
      format: "morph.canvas.package",
      version: 1,
      document: { ...emptyCanvas(), items: [file] },
      media: { [file.id]: "media/0" },
      integrity: { "media/0": "wrong-checksum" },
    };
    const extras: Record<string, Uint8Array>[] = [
      { "../escape": new Uint8Array([1]) },
      {},
      { "media/0": new Uint8Array([1]) },
    ];
    for (const extra of extras) {
      const bytes = zipSync({
        "canvas.json": new Uint8Array(new TextEncoder().encode(JSON.stringify(manifest))),
        ...extra,
      });
      await expect(
        importCanvasPackage(
          new NodeFile([new Uint8Array(bytes).buffer], "invalid.zip") as unknown as File,
          upload,
        ),
      ).rejects.toThrow();
    }
    expect(upload).not.toHaveBeenCalled();
  });

  it("uses measured geometry and owning steps for hidden version connections", () => {
    const generation: CanvasItem = {
      id: "image",
      kind: "generation",
      modality: "image",
      prompt: "Poster",
      x: 10,
      y: 20,
      width: 360,
      height: 440,
      versions: [{ id: "v", file_id: file.id, prompt: "Poster", created_at: 1 }],
    };
    const target: CanvasItem = {
      ...generation,
      id: "next",
      modality: "text",
      x: 600,
      versions: [],
    };
    const board: CanvasDocument = {
      ...emptyCanvas(),
      items: [generation, target, file],
      edges: [{ id: "link", source: file.id, target: target.id }],
    };
    const layout = canvasExportItems(board, { layout: [{ ...generation, height: 700 }, target] });
    expect(layout).toHaveLength(2);
    expect(canvasLayoutConnections(board, layout)[0]).toMatchObject({
      x: 370,
      y: 370,
      endX: 600,
      endY: 240,
    });
    expect(canvasExportItems(board, { scope: "selection", selected: [target.id] })).toEqual([
      target,
    ]);
  });

  it("retains hidden historical files without consuming visible object slots", () => {
    const generation: CanvasItem = {
      id: "generation",
      kind: "generation",
      modality: "image",
      prompt: "Poster",
      x: 0,
      y: 0,
      width: 360,
      height: 440,
      versions: [],
    };
    const files = Array.from({ length: 500 }, (_, index) => ({
      ...file,
      id: `asset-${index}`,
      file: { ...file.file, path: `${index}.png` },
      provenance: { parent_id: generation.id },
    }));
    const board = { ...emptyCanvas(), items: [generation, ...files] };
    expect(canvasObjectCount(board.items)).toBe(1);
    expect(canvasSchema.safeParse(board).success).toBe(true);
    expect(
      canvasSchema.safeParse({
        ...board,
        items: [
          ...board.items,
          ...Array.from({ length: 300 }, (_, index) => ({ ...generation, id: `node-${index}` })),
        ],
      }).success,
    ).toBe(false);
  });

  it("writes complete multipage PDF page trees and cross-reference offsets", async () => {
    vi.stubGlobal("Blob", NodeBlob);
    const blob = canvasPdfPages(
      [1, 2].map(() => ({ jpeg: new Uint8Array([255, 216, 255, 217]), width: 800, height: 600 })),
    );
    const bytes = new Uint8Array(await blob.arrayBuffer());
    const text = new TextDecoder().decode(bytes);
    expect(text).toContain("/Kids [3 0 R 6 0 R] /Count 2");
    const start = Number(/startxref\n(\d+)/.exec(text)?.[1]);
    expect(new TextDecoder().decode(bytes.slice(start, start + 4))).toBe("xref");
    for (const [index, line] of (
      text.split("xref\n0 ")[1]?.split("\n").slice(2, 10) ?? []
    ).entries()) {
      const offset = Number(line.slice(0, 10));
      expect(new TextDecoder().decode(bytes.slice(offset, offset + 7))).toBe(`${index + 1} 0 obj`);
    }
  });
});
