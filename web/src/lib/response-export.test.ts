import { afterEach, describe, expect, it, vi } from "vitest";
import { api } from "./api";
import { exportResponse } from "./response-export";
import { responseFiles } from "./response-files";

vi.mock("./api", () => ({ api: { fileMeta: vi.fn(), fileContent: vi.fn() } }));
afterEach(() => vi.clearAllMocks());

const reference = { root: "output" as const, path: "结果.png" };
const file = {
  ...reference,
  name: "结果.png",
  mime: "image/png",
  type: "file" as const,
  size_bytes: 4,
  modified_at: 1,
};
const content =
  "Full **response**\n\n![Result](morph-file://output/%E7%BB%93%E6%9E%9C.png)\n\n[Open file](file:///private/result.png)\n\n[Website](https://example.com)\n\nEnd";

describe("single response export", () => {
  it("collects Markdown references including reference-style images, without parsing code as media", () => {
    const files = responseFiles(
      "![First][result]\n\n[result]: /api/artifacts/art_example\n\n`![Code](morph-file://output/code.png)`\n\n![Again](/api/artifacts/art_example)",
    );
    expect(files).toEqual([
      { reference: { path: "", artifact: "art_example" }, label: "Again", image: true },
    ]);
  });
  it("exports formatted text without fetching images or leaking local file URLs", async () => {
    const html = await exportResponse("session", content, false);
    expect(html).toContain("<strong>response</strong>");
    expect(html).toContain("[Result]");
    expect(html).toContain('href="https://example.com"');
    expect(html).not.toContain("morph-file:");
    expect(html).not.toContain("file:///");
    expect(html).not.toContain("/private/result.png");
    expect(api.fileMeta).not.toHaveBeenCalled();
    expect(api.fileContent).not.toHaveBeenCalled();
  });
  it("embeds only explicitly selected local images using authenticated file reads", async () => {
    vi.mocked(api.fileMeta).mockResolvedValue(file);
    vi.mocked(api.fileContent).mockResolvedValue(new Blob(["data"], { type: "image/png" }));
    const html = await exportResponse("session", content, true);
    expect(api.fileMeta).toHaveBeenCalledWith("session", reference);
    expect(api.fileContent).toHaveBeenCalledWith("session", reference, true);
    expect(html).toContain('src="data:image/png;base64,ZGF0YQ=="');
    expect(html).not.toContain("morph-file:");
    expect(html).not.toContain("/api/sessions");
  });
  it("removes executable HTML, dangerous links and external image requests", async () => {
    const html = await exportResponse(
      "session",
      '<script>alert(1)</script>\n\n![Remote](https://example.com/track.png)\n\n[Unsafe](javascript:alert%281%29)\n\n<iframe src="https://example.com"></iframe>\n\n<img src=x onerror=alert(1)>',
      true,
    );
    const parsed = new DOMParser().parseFromString(html, "text/html");
    expect(parsed.querySelector("script,iframe,img,[onerror],a")).toBeNull();
    expect(parsed.querySelector('meta[http-equiv="Content-Security-Policy"]')).toBeTruthy();
    expect(api.fileContent).not.toHaveBeenCalled();
  });
  it("rejects oversized images before downloading and reports inaccessible files", async () => {
    vi.mocked(api.fileMeta).mockResolvedValueOnce({ ...file, size_bytes: 9 * 1024 * 1024 });
    await expect(exportResponse("session", content, true)).rejects.toThrow("8 MiB");
    expect(api.fileContent).not.toHaveBeenCalled();
    vi.mocked(api.fileMeta).mockRejectedValueOnce(new Error("File unavailable"));
    await expect(exportResponse("session", content, true)).rejects.toThrow("File unavailable");
  });
  it("rejects SVG media and bytes whose type no longer matches the safe formats", async () => {
    vi.mocked(api.fileMeta).mockResolvedValueOnce({ ...file, mime: "image/svg+xml" });
    await expect(exportResponse("session", content, true)).rejects.toThrow("PNG, JPEG");
    expect(api.fileContent).not.toHaveBeenCalled();
    vi.mocked(api.fileMeta).mockResolvedValueOnce(file);
    vi.mocked(api.fileContent).mockResolvedValueOnce(
      new Blob(["<svg/>"], { type: "image/svg+xml" }),
    );
    await expect(exportResponse("session", content, true)).rejects.toThrow("format changed");
  });
});
