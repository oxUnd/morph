import { describe, expect, it } from "vitest";
import { appendCanvas } from "@/components/canvas/canvas-studio";
import { type CanvasDocument, canvasSchema, emptyCanvas } from "./canvas";
import { duplicateCanvasItems } from "./canvas-commands";
import {
  type CanvasGeneration,
  canvasBoardItems,
  canvasInputLabel,
  chooseVersion,
  creativeStep,
  currentVersion,
  generationVersions,
  indexCanvasOutputs,
  recordVersions,
  sameCanvasFile,
} from "./canvas-creative";
import { invalidateCanvas } from "./canvas-document";
import type { ManagedFile } from "./files";

const file: ManagedFile & { type: "file" } = {
  root: "output",
  path: "result.png",
  name: "result.png",
  type: "file",
  mime: "image/png",
  size_bytes: 100,
  modified_at: 1,
};
const node: CanvasGeneration = {
  id: "create",
  kind: "generation",
  modality: "image",
  prompt: "Warm studio poster",
  x: 0,
  y: 0,
  width: 360,
  height: 440,
};
const board: CanvasDocument = { ...emptyCanvas(), items: [node] };

describe("primary creative journey data", () => {
  it("distinguishes untitled inputs using the prompt while preferring explicit titles", () => {
    expect(canvasInputLabel(node)).toBe("Warm studio poster");
    expect(canvasInputLabel({ ...node, title: "  Cover  " })).toBe("Cover");
    expect(canvasInputLabel({ ...node, prompt: " " })).toBe("image generation");
  });

  it("consolidates incidental aliases while retaining an explicitly duplicated placement", () => {
    const reference = {
      id: "reference",
      kind: "file" as const,
      file,
      x: 0,
      y: 0,
      width: 280,
      height: 240,
    };
    const source = { ...emptyCanvas(), items: [reference] };
    expect(
      canvasBoardItems({ ...source, items: [reference, { ...reference, id: "alias" }] }),
    ).toHaveLength(1);
    expect(canvasBoardItems(duplicateCanvasItems(source, [reference.id]))).toHaveLength(2);
  });
  it("remaps imported version file references and preserves final choices, including unavailable history", () => {
    const generated = recordVersions(board, node.id, [file], "", "turn", node.prompt);
    const version = (generated.items[0] as CanvasGeneration).versions?.[0];
    const finalized = chooseVersion(generated, node.id, version?.id as string, true);
    const imported = appendCanvas(
      emptyCanvas(),
      canvasSchema.parse(JSON.parse(JSON.stringify(finalized))),
    );
    const step = imported.items.find((item) => item.kind === "generation") as CanvasGeneration;
    expect(step.id).not.toBe(node.id);
    expect(step.final_version).toBe(version?.id);
    expect(imported.items.some((item) => item.id === step.versions?.[0].file_id)).toBe(true);
    expect(step.versions?.[0].file_id).not.toBe(version?.file_id);
    expect(canvasBoardItems(imported)).toHaveLength(1);
    const missing = appendCanvas(emptyCanvas(), { ...finalized, items: [finalized.items[0]] });
    expect((missing.items[0] as CanvasGeneration).versions).toHaveLength(1);
    expect((missing.items[0] as CanvasGeneration).final_version).toBe(version?.id);
  });
  it("keeps several outputs inside one creation step, deduplicates API aliases and retains final choices on rerun", () => {
    let document = recordVersions(
      board,
      node.id,
      [file, { ...file, artifact: "artifact" }, { ...file, path: "alternate.png" }],
      "",
      "first",
      node.prompt,
    );
    let step = document.items[0] as CanvasGeneration;
    expect(step.versions).toHaveLength(2);
    expect(canvasBoardItems(document).map((item) => item.id)).toEqual([node.id]);
    document = chooseVersion(document, node.id, step.versions?.[0].id as string, true);
    const finalized = (document.items[0] as CanvasGeneration).final_version;
    document = recordVersions(
      document,
      node.id,
      [{ ...file, path: "new.png" }],
      "",
      "next",
      "More contrast",
    );
    step = canvasSchema.parse(JSON.parse(JSON.stringify(document))).items[0] as CanvasGeneration;
    expect(step.versions).toHaveLength(3);
    expect(step.final_version).toBe(finalized);
    expect(step.active_version).not.toBe(finalized);
    expect(step.output_ids).toEqual([step.versions?.[2].file_id]);
    expect(board.items).toEqual([node]);
  });

  it("selects a previous output as the sole downstream input and invalidates dependent steps", () => {
    const generated = recordVersions(
      board,
      node.id,
      [file, { ...file, path: "other.png" }],
      "",
      "turn",
      node.prompt,
    );
    const step = generated.items[0] as CanvasGeneration;
    const before: CanvasDocument = {
      ...generated,
      items: [...generated.items, { ...node, id: "next", status: "completed" }],
      edges: [{ id: "edge", source: node.id, target: "next" }],
    };
    const after = invalidateCanvas(
      before,
      chooseVersion(before, node.id, step.versions?.[0].id as string),
    );
    expect((after.items[0] as CanvasGeneration).output_ids).toEqual([step.versions?.[0].file_id]);
    expect(after.items.find((item) => item.id === "next")).toHaveProperty("status", "stale");
    expect(after.items.filter((item) => item.kind === "file")).toHaveLength(2);
  });

  it("preserves text versions and current/final selection through JSON reload", () => {
    let document = recordVersions(
      { ...board, items: [{ ...node, modality: "text" }] },
      node.id,
      [],
      "First draft",
      "first",
      "Write a headline",
    );
    document = recordVersions(document, node.id, [], "Second draft", "second", "Make it shorter");
    const first = (document.items[0] as CanvasGeneration).versions?.[0];
    document = chooseVersion(document, node.id, first?.id as string, true);
    const restored = canvasSchema.parse(JSON.parse(JSON.stringify(document)));
    expect(currentVersion(restored, restored.items[0] as CanvasGeneration)?.text).toBe(
      "First draft",
    );
    expect((restored.items[0] as CanvasGeneration).output_text).toBe("First draft");
  });

  it("presents legacy outputs and aliases once without deleting or rewriting the saved board", () => {
    const document: CanvasDocument = {
      ...board,
      items: [
        node,
        {
          id: "old",
          kind: "file",
          file,
          provenance: { parent_id: node.id },
          x: 400,
          y: 0,
          width: 280,
          height: 240,
        },
        {
          id: "alias",
          kind: "file",
          file: { ...file, artifact: "art" },
          x: 720,
          y: 0,
          width: 280,
          height: 240,
        },
        {
          id: "distinct",
          kind: "file",
          file: { ...file, path: "uploaded-copy.png" },
          x: 1000,
          y: 0,
          width: 280,
          height: 240,
        },
      ],
    };
    const saved = JSON.stringify(document);
    expect(generationVersions(document, node)).toHaveLength(1);
    expect(canvasBoardItems(document).map((item) => item.id)).toEqual([node.id, "distinct"]);
    expect(JSON.stringify(document)).toBe(saved);
    expect(sameCanvasFile(file, { ...file, artifact: "api-alias" })).toBe(true);
  });

  it("creates a typed step from reference files and notes, rejects excessive inputs and unavailable versions", () => {
    const reference = {
      id: "reference",
      kind: "file" as const,
      file,
      x: 0,
      y: 0,
      width: 280,
      height: 240,
    };
    const source = {
      ...emptyCanvas(),
      items: [
        reference,
        {
          id: "brief",
          kind: "note" as const,
          text: "Soft light",
          x: 0,
          y: 280,
          width: 280,
          height: 220,
        },
      ],
    };
    const next = creativeStep(source, ["reference", "brief"], "image", "Create a poster");
    expect(next.document.edges?.map((edge) => edge.type)).toEqual(["image", "text"]);
    expect(source.items).toHaveLength(2);
    expect(() =>
      creativeStep(
        {
          ...board,
          items: Array.from({ length: 17 }, (_, index) => ({
            ...reference,
            file: { ...file, path: `reference-${index}.png` },
            id: String(index),
          })),
        },
        Array.from({ length: 17 }, (_, index) => String(index)),
        "image",
        "Make it",
      ),
    ).toThrow("16");
    const generated = recordVersions(board, node.id, [file], "", "turn", node.prompt);
    const version = (generated.items[0] as CanvasGeneration).versions?.[0];
    expect(() =>
      chooseVersion({ ...generated, items: [generated.items[0]] }, node.id, version?.id as string),
    ).toThrow("no longer");
    expect(() =>
      recordVersions(
        {
          ...board,
          items: [
            {
              ...node,
              versions: Array.from({ length: 300 }, (_, index) => ({
                id: String(index),
                text: "prior",
                prompt: "old",
                created_at: 1,
              })),
            },
          ],
        },
        node.id,
        [file],
        "",
        "turn",
        "next",
      ),
    ).toThrow("300-version");
  });
});

it("indexes shared and legacy outputs in the original board order", () => {
  const other: CanvasGeneration = { ...node, id: "other", output_ids: ["shared"] };
  const first: CanvasGeneration = { ...node, output_ids: ["shared", "new"] };
  const document: CanvasDocument = {
    ...emptyCanvas(),
    items: [
      first,
      other,
      ...["old", "new", "shared"].map((id) => ({
        id,
        kind: "file" as const,
        x: 0,
        y: 0,
        width: 160,
        height: 200,
        file: { ...file, path: id },
        provenance: { parent_id: node.id, prompt: id },
      })),
    ],
  };
  const index = indexCanvasOutputs(document);
  for (const step of [first, other])
    expect(generationVersions(document, step, index)).toEqual(generationVersions(document, step));
  expect(generationVersions(document, first, index).map((v) => v.file_id)).toEqual([
    "old",
    "new",
    "shared",
  ]);
  expect(generationVersions(document, other, index).map((v) => v.file_id)).toEqual(["shared"]);
});
