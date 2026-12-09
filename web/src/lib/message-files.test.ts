import { describe, expect, it } from "vitest";
import { fileMention } from "./file-mentions";
import { fileMessageDisplay, messageFiles, messageWithFiles } from "./message-files";
import { messageWithQuote } from "./quoted-reply";

const selected = [
  {
    id: "one",
    file: {
      root: "output" as const,
      path: "图 #1.png",
      name: "图 [1].png",
      type: "file" as const,
      mime: "image/png",
      size_bytes: 12,
      modified_at: 1,
    },
  },
];

describe("message file references", () => {
  it("restores mention-only queued feedback and deduplicates overlap with the attachment list", () => {
    const file = selected[0]?.file;
    if (!file) throw new Error("Missing file fixture");
    const text = fileMention("image.png", file);
    const context =
      '\n\nAttached local files for file and media tools:\n[{"path":"/private/image.png","mime":"image/png"}]';
    expect(fileMessageDisplay(text + context)).toBe(text);
    const attached = messageWithFiles(text, selected);
    expect(fileMessageDisplay(attached + context)).toBe(attached);
    const quoted = messageWithFiles(
      messageWithQuote(text, {
        id: "quoted",
        text: fileMention("other.pdf", { root: "output", path: "other.pdf" }),
      }),
      selected,
    );
    expect(fileMessageDisplay(quoted + context)).toBe(quoted);
  });
  it("round trips file names and canonical links without exposing native paths", () => {
    const text = messageWithFiles("Edit this image", selected);
    expect(text).toContain("morph-file://output/");
    expect(messageFiles(text)).toEqual({
      text: "Edit this image",
      files: [{ name: "图 [1].png", reference: { root: "output", path: "图 #1.png" } }],
    });
  });
  it("keeps attachment-only requests and ordinary text usable", () => {
    expect(messageWithFiles("", selected)).toContain("Use the attached files.");
    for (const text of ["Ordinary text", "Example\n\nAttached files:\nnot a file reference"])
      expect(messageFiles(text)).toEqual({ text, files: [] });
  });
  it("restores a steered message without duplicating its model-only file context", () => {
    const display = messageWithFiles("Use this", selected);
    const stored =
      display +
      '\n\nAttached local files for file and media tools:\n[{"path":"/private/output/image.png","mime":"image/png"}]';
    expect(fileMessageDisplay(stored)).toBe(display);
    expect(
      fileMessageDisplay("Text\n\nAttached local files for file and media tools:\n[]"),
    ).toContain("Attached local files");
  });
});
