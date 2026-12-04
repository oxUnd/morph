import { describe, expect, it, vi } from "vitest";
import { prepareHtmlPreview } from "./html-preview";

describe("HTML file preview", () => {
  it("loads local images, styles and CSS dependencies through the file protocol", async () => {
    const load = vi.fn(async (reference) =>
      reference.path.endsWith("css")
        ? new Blob(['body { background: url("../image.png") }'], { type: "text/css" })
        : new Blob(["image"], { type: "image/png" }),
    );
    let index = 0;
    const html = await prepareHtmlPreview(
      '<link rel="stylesheet" href="css/site.css"><img src="image.png"><a href="docs/report.md">Report</a>',
      { root: "workspace", path: "demo/page.html" },
      load,
      () => `blob:preview-${index++}`,
    );
    expect(load.mock.calls.map(([reference]) => reference.path)).toEqual([
      "demo/css/site.css",
      "demo/image.png",
    ]);
    expect(html).toContain('src="blob:preview-0"');
    expect(html).toContain("data-morph-file=");
    expect(html).toContain("demo/docs/report.md");
    expect(html).not.toContain("Authorization");
  });
  it("rejects cyclic CSS instead of waiting forever", async () => {
    await expect(
      prepareHtmlPreview(
        '<link href="a.css">',
        { root: "workspace", path: "page.html" },
        async () => new Blob(['@import url("a.css");'], { type: "text/css" }),
        vi.fn(),
      ),
    ).rejects.toThrow("cyclic");
  });
  it("removes navigation overrides and refuses unresolved local dependencies", async () => {
    const html = await prepareHtmlPreview(
      '<base href="/api/"><meta http-equiv="refresh" content="0;url=/api/"><iframe src="/api/"></iframe><h1>Demo</h1>',
      { root: "workspace", path: "demo.html" },
      vi.fn(),
      vi.fn(),
    );
    expect(html).not.toContain("<base");
    expect(html).not.toContain("http-equiv");
    expect(html).not.toContain("<iframe");
    await expect(
      prepareHtmlPreview(
        '<img src="missing.png">',
        { root: "workspace", path: "demo.html" },
        async () => {
          throw new Error("not found");
        },
        vi.fn(),
      ),
    ).rejects.toThrow("not found");
  });
});
