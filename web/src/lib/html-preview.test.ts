import { describe, expect, it, vi } from "vitest";
import { prepareHtmlPreview } from "./html-preview";

describe("HTML file preview", () => {
  it("loads local images, styles and CSS dependencies through the file protocol", async () => {
    const load = vi.fn(async (reference) =>
      reference.path.endsWith("css")
        ? new Blob(['body { background: url("../image.png") }'], { type: "text/css" })
        : new Blob(["image"], { type: "image/png" }),
    );
    const html = await prepareHtmlPreview(
      '<link rel="stylesheet" href="css/site.css"><img src="image.png"><a href="docs/report.md">Report</a>',
      { root: "workspace", path: "demo/page.html" },
      load,
    );
    expect(load.mock.calls.map(([reference]) => reference.path)).toEqual([
      "demo/css/site.css",
      "demo/image.png",
    ]);
    expect(html).toContain('src="data:image/png;base64,aW1hZ2U="');
    const css = html.match(/data:text\/css;base64,([^"]+)/)?.[1];
    expect(atob(css ?? "")).toContain('url("data:image/png;base64,aW1hZ2U=")');
    expect(html).toContain("data-morph-file=");
    expect(html).toContain("demo/docs/report.md");
    expect(html).not.toContain("Authorization");
  });
  it("counts repeated images toward the embedded preview size without reading them again", async () => {
    const load = vi.fn(async () => new Blob([new Uint8Array(1024 * 1024)], { type: "image/png" }));
    await expect(
      prepareHtmlPreview(
        '<img src="image.png">'.repeat(33),
        { root: "workspace", path: "page.html" },
        load,
        "canvas",
      ),
    ).rejects.toThrow("32 MB");
    expect(load).toHaveBeenCalledTimes(1);
  });
  it("rejects cyclic CSS instead of waiting forever", async () => {
    await expect(
      prepareHtmlPreview(
        '<link href="a.css">',
        { root: "workspace", path: "page.html" },
        async () => new Blob(['@import url("a.css");'], { type: "text/css" }),
      ),
    ).rejects.toThrow("cyclic");
  });
  it("removes navigation overrides and refuses unresolved local dependencies", async () => {
    const html = await prepareHtmlPreview(
      '<base href="/api/"><meta http-equiv="refresh" content="0;url=/api/"><iframe src="/api/"></iframe><h1>Demo</h1>',
      { root: "workspace", path: "demo.html" },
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
      ),
    ).rejects.toThrow("not found");
  });
});

it("keeps Canvas local to the page folder and omits frame navigation and file bridges", async () => {
  const load = vi.fn(async () => new Blob(["front"], { type: "image/jpeg" }));
  const page = await prepareHtmlPreview(
    '<meta http-equiv="refresh" content="0;url=https://example.com"><iframe src="page.html"></iframe>' +
      '<img src="front.jpg"><img src="./front.jpg"><img src="../secret.png"><img src="/private">' +
      '<img src="morph-file://output/other.jpg"><img src="https://example.com/img">' +
      '<a href="other.html">Skip</a><img src="data:image/png;base64,AAAA">',
    { root: "workspace", path: "postcard/index.html" },
    load,
    "canvas",
  );
  expect(load).toHaveBeenCalledExactlyOnceWith({ root: "workspace", path: "postcard/front.jpg" });
  expect(page.match(/data:image\/jpeg;base64,ZnJvbnQ=/g)).toHaveLength(2);
  expect(page).toContain("Content-Security-Policy");
  expect(page).toContain("default-src 'none'");
  expect(page).toContain("data:image/png;base64,AAAA");
  expect(page).not.toMatch(
    /morph.open-file|other.html|<iframe|secret.png|example.com|\/private|other.jpg/,
  );
});
