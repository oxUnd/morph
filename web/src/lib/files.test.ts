import { describe, expect, it } from "vitest";
import { fileQuery, fileReference, fileUri } from "./files";

describe("file manager references", () => {
  it("resolves historical relative, absolute and file URI links", () => {
    expect(fileReference("demo/page.html")).toEqual({ path: "demo/page.html" });
    expect(fileReference("/Users/me/workspace/报告.md")).toEqual({
      path: "/Users/me/workspace/报告.md",
    });
    expect(fileReference("file:///Users/me/a%20b.md")).toEqual({ path: "/Users/me/a b.md" });
    expect(fileReference("../image.png", { root: "workspace", path: "demo/docs/a.md" })).toEqual({
      root: "workspace",
      path: "demo/image.png",
    });
  });
  it("round trips canonical references and encodes query boundaries", () => {
    const reference = { root: "output" as const, path: "图 #1&a.png" };
    expect(fileReference(fileUri(reference))).toEqual(reference);
    expect(new URLSearchParams(fileQuery(reference)).get("path")).toBe(reference.path);
    expect(fileReference("/api/artifacts/art_demo")).toEqual({ path: "", artifact: "art_demo" });
  });
  it("leaves external URLs alone and refuses escaping relative paths", () => {
    for (const value of [
      "https://example.com",
      "mailto:a@b.com",
      "//example.com/a",
      "#section",
      "javascript:alert(1)",
      "file://remote/a",
      "../../secret",
      "morph-file://unknown/a",
    ])
      expect(fileReference(value)).toBeNull();
  });
});
