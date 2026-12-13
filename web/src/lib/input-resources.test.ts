import { describe, expect, it } from "vitest";
import { type CanvasItem, emptyCanvas } from "./canvas";
import { fileReference, fileUri } from "./files";
import {
  canvasInputResources,
  canvasReference,
  canvasUri,
  messageResources,
  messageWithResources,
  RESOURCE_MODEL_CONTEXT,
  resourceMention,
  resourceMentions,
  resourceMessageDisplay,
} from "./input-resources";

const geometry = { x: 0, y: 0, width: 280, height: 220 };
const note: CanvasItem = {
  ...geometry,
  id: "brief",
  kind: "note",
  text: "# Original\n\n**Markdown**",
};
const generation: CanvasItem = {
  ...geometry,
  id: "script",
  kind: "generation",
  modality: "text",
  title: "Same name",
  prompt: "Write",
  versions: [
    { id: "old", text: "Exact older result", created_at: 1, prompt: "Write" },
    { id: "new", text: "Newer result", created_at: 2, prompt: "Write" },
  ],
  active_version: "old",
  final_version: "old",
};

describe("typed input resources", () => {
  it("retains Morph schemes, workspace paths, short canvas IDs and template identity", () => {
    expect(fileUri({ root: "output", path: "人物 [1].png" })).toMatch(/^morph-file:\/\//);
    expect(fileReference("morph-file://workspace/uploads/a%20b.png")).toEqual({
      root: "workspace",
      path: "uploads/a b.png",
    });
    expect(fileReference("morph-file://workspace/%2e%2e/secret")).toBeNull();
    expect(canvasReference("morph-canvas://card-id", "ses_owner")).toEqual({
      session: "ses_owner",
      item: "card-id",
    });
    const ref = { session: "ses_owner", template: "story", item: "frame", version: "v:old" };
    expect(canvasReference(canvasUri(ref))).toEqual(ref);
    expect(canvasReference("morph-canvas://ses_owner")).toEqual({ session: "ses_owner" });
    expect(canvasReference("morph-canvas://ses_owner/%2fsecret")).toBeNull();
  });
  it("restores readable mentions including explicit typed file and canvas URIs", () => {
    const resource = {
      uri: "morph-canvas://ses_owner/frame",
      name: "章节 [1]",
      kind: "frame" as const,
    };
    const text =
      resourceMention(resource) + " @morph-file://workspace/uploads/a.png @morph-canvas://brief";
    const refs = resourceMentions(text, "ses_owner");
    expect(refs.map((entry) => entry.resource.uri)).toEqual([
      resource.uri,
      "morph-file://workspace/uploads/a.png",
      "morph-canvas://ses_owner/brief",
    ]);
    expect(refs[0].name).toBe(resource.name);
    expect(resourceMentions("person@example.com [@x](https://example.com)")).toEqual([]);
  });
  it("preserves frame and whole-board attachment kinds across history serialization", () => {
    const resources = [
      {
        id: "frame",
        resource: {
          uri: "morph-canvas://ses_owner/frame",
          name: "Opening scene",
          kind: "frame" as const,
          count: 3,
        },
      },
      {
        id: "board",
        resource: {
          uri: "morph-canvas://ses_owner",
          name: "Entire canvas",
          kind: "canvas" as const,
        },
      },
    ];
    const text = messageWithResources("**Compare** the scenes", resources);
    expect(text).not.toContain("node_id");
    expect(messageResources(text)).toEqual({
      text: "**Compare** the scenes",
      resources: resources.map((entry) => entry.resource),
    });
    expect(messageResources("Ordinary JSON: {}").text).toBe("Ordinary JSON: {}");
  });
  it("pins selected versions and keeps a frame as one attachment", () => {
    const frame: CanvasItem = { ...geometry, id: "frame", kind: "frame", title: "Opening scene" };
    const document = {
      ...emptyCanvas(),
      items: [frame, { ...note, group: frame.id }, { ...generation, group: frame.id }],
    };
    expect(canvasInputResources(document, "ses_owner", [generation])[0].uri).toBe(
      "morph-canvas://ses_owner/script?version=old",
    );
    const grouped = canvasInputResources(document, "ses_owner", [frame, document.items[1]]);
    expect(grouped).toHaveLength(1);
    expect(grouped[0]).toMatchObject({
      name: "Opening scene",
      kind: "frame",
      count: 2,
      uri: "morph-canvas://ses_owner/frame",
    });
  });
  it("retains the exact finalized text result's generation and version", () => {
    const document = { ...emptyCanvas(), items: [generation] };
    const finalized: CanvasItem = { ...note, id: generation.id, text: "Exact older result" };
    expect(canvasInputResources(document, "ses_owner", [finalized])[0].uri).toBe(
      "morph-canvas://ses_owner/script?version=old",
    );
  });
  it("hides validated model-only metadata while reconstructing named history attachments", () => {
    const uri = "morph-canvas://ses_owner/frame";
    const model =
      "Compare the scene." +
      RESOURCE_MODEL_CONTEXT +
      JSON.stringify([
        {
          uri,
          name: "Opening scene",
          kind: "frame",
          count: 2,
          items: [{ text: "Model-only Markdown" }],
        },
      ]) +
      "\n\nAttached local files for file and media tools:\n" +
      JSON.stringify([{ path: "/private/workspace/a.png", mime: "image/png" }]);
    const display = resourceMessageDisplay(model);
    expect(display).not.toContain("Model-only Markdown");
    expect(display).not.toContain("/private/");
    expect(messageResources(display)).toMatchObject({
      text: "Compare the scene.",
      resources: [{ uri, name: "Opening scene", kind: "frame", count: 2 }],
    });
    const ordinary = "User text" + RESOURCE_MODEL_CONTEXT + "not valid metadata";
    expect(resourceMessageDisplay(ordinary)).toBe(ordinary);
  });
  it("shows legacy canvas JSON as named attachments without changing ordinary JSON", () => {
    const prefix =
      "Canvas references (reference inputs only; change these cards only when explicitly requested):\n";
    const content =
      `${prefix}${JSON.stringify([{ node_id: "brief", name: "Brief [1]", kind: "note" }])}\n\n` +
      'Canvas text {"node_id":"brief"}:\n# Keep Markdown\n\nCompare these.';
    expect(messageResources(content, "ses_owner")).toEqual({
      text: "Brief [1]:\n# Keep Markdown\n\nCompare these.",
      resources: [{ uri: "morph-canvas://ses_owner/brief", name: "Brief [1]", kind: "note" }],
    });
    expect(messageResources(`${prefix}[invalid]`, "ses_owner").text).toContain("[invalid]");
  });
});
