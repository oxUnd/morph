import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { fireEvent, render, waitFor } from "@testing-library/react";
import { StrictMode } from "react";
import { afterEach, expect, it, vi } from "vitest";
import { CanvasFile } from "@/components/canvas/canvas-file";
import { api } from "@/lib/api";
import type { ManagedFile } from "@/lib/files";
import { mediaImages } from "@/lib/media-image";
import { FileThumbnail } from "./file-thumbnail";

afterEach(() => {
  vi.restoreAllMocks();
  vi.unstubAllGlobals();
});

it("keeps canvas thumbnails loaded when StrictMode reattaches refs and releases them on unmount", async () => {
  vi.stubGlobal("IntersectionObserver", undefined);
  const file: ManagedFile = {
    root: "output",
    path: "art.png",
    name: "art.png",
    type: "file",
    mime: "image/png",
    size_bytes: 100,
    modified_at: 1,
    stream_url: "/api/sessions/s/files/content?path=art.png",
  };
  vi.spyOn(api, "fileMeta").mockResolvedValue(file);
  const measure = vi.fn();
  const view = render(
    <StrictMode>
      <QueryClientProvider client={new QueryClient()}>
        <FileThumbnail sessionId="s" file={file} onImageSize={measure} />
      </QueryClientProvider>
    </StrictMode>,
  );
  await waitFor(() =>
    expect(view.container.querySelector("img")?.getAttribute("src")).toBe(file.stream_url),
  );
  const image = view.container.querySelector("img");
  Object.defineProperties(image, {
    naturalWidth: { configurable: true, value: 1400 },
    naturalHeight: { configurable: true, value: 600 },
  });
  fireEvent.load(image as HTMLImageElement);
  expect(measure).toHaveBeenCalledWith({ width: 1400, height: 600 });
  view.unmount();
  expect(image?.hasAttribute("src")).toBe(false);
});

it.each([
  { mime: "image/png", name: "image.png", rendered: false },
  { mime: "video/mp4", name: "clip.mp4", rendered: true },
  { mime: "audio/mpeg", name: "song.mp3", rendered: true },
  { mime: "image/heic", name: "photo.HEIC", rendered: true },
])(
  "lazily streams $mime thumbnails and falls back after media errors",
  async ({ mime, name, rendered }) => {
    vi.spyOn(HTMLMediaElement.prototype, "pause").mockImplementation(() => {});
    vi.spyOn(HTMLMediaElement.prototype, "load").mockImplementation(() => {});
    let enter: IntersectionObserverCallback | undefined;
    const disconnect = vi.fn();
    vi.stubGlobal(
      "IntersectionObserver",
      class {
        constructor(callback: IntersectionObserverCallback) {
          enter = callback;
        }
        observe() {}
        disconnect = disconnect;
      },
    );
    const file: ManagedFile = {
      root: "output",
      path: name,
      name,
      type: "file",
      mime,
      size_bytes: 64 * 1024 * 1024,
      modified_at: 1,
      version: "current",
      stream_url: `/api/sessions/s/files/content?path=${name}`,
    };
    const meta = vi.spyOn(api, "fileMeta").mockResolvedValue(file);
    const content = vi.spyOn(api, "fileContent");
    const decode = vi
      .spyOn(mediaImages, "decode")
      .mockResolvedValue(new Blob(["cover"], { type: "image/jpeg" }));
    vi.spyOn(URL, "createObjectURL").mockReturnValue("blob:cover");
    vi.spyOn(URL, "revokeObjectURL").mockImplementation(() => {});
    const view = render(
      <QueryClientProvider client={new QueryClient()}>
        <FileThumbnail sessionId="s" file={file} />
      </QueryClientProvider>,
    );
    expect(meta).not.toHaveBeenCalled();
    enter?.([{ isIntersecting: true }] as IntersectionObserverEntry[], {} as IntersectionObserver);
    await waitFor(() => expect(view.container.querySelector("img")).not.toBeNull());
    const media = view.container.querySelector("img") as HTMLElement;
    if (rendered) {
      expect(media.getAttribute("src")).toBe("blob:cover");
      expect(decode).toHaveBeenCalledWith(
        expect.objectContaining({ url: `${file.stream_url}&version=current`, size: 256 }),
        expect.any(AbortSignal),
      );
    } else expect(media.getAttribute("src")).toBe(`${file.stream_url}&version=current`);
    expect(content).not.toHaveBeenCalled();
    expect(view.container.querySelector("video,audio")).toBeNull();
    enter?.([{ isIntersecting: false }] as IntersectionObserverEntry[], {} as IntersectionObserver);
    await waitFor(() => expect(view.container.querySelector("img")).toBeNull());
    expect(media.hasAttribute("src")).toBe(false);
    enter?.([{ isIntersecting: true }] as IntersectionObserverEntry[], {} as IntersectionObserver);
    await waitFor(() => expect(view.container.querySelector("img")).not.toBeNull());
    fireEvent.error(view.container.querySelector("img") as HTMLElement);
    expect(view.container.querySelector("img")).toBeNull();
    expect(view.container.querySelector("svg")).not.toBeNull();
  },
);

it("identifies canvas videos even if the poster cannot be decoded", async () => {
  vi.stubGlobal("IntersectionObserver", undefined);
  const file: ManagedFile & { type: "file" } = {
    root: "output",
    path: "clip.mp4",
    name: "clip.mp4",
    type: "file",
    mime: "video/mp4",
    size_bytes: 100,
    modified_at: 1,
  };
  vi.spyOn(api, "fileMeta").mockResolvedValue(file);
  vi.spyOn(mediaImages, "decode").mockResolvedValue(null);
  vi.spyOn(api, "fileMediaInfo").mockResolvedValue({
    duration_seconds: 12.08,
    width: 1280,
    height: 720,
    aspect_width: 9,
    aspect_height: 16,
  });
  const view = render(
    <QueryClientProvider client={new QueryClient()}>
      <CanvasFile
        fitContent
        sessionId="s"
        item={{ id: "video", kind: "file", x: 0, y: 0, width: 300, height: 200, file }}
      />
    </QueryClientProvider>,
  );
  expect(await view.findByText("0:12")).toBeTruthy();
  expect(
    view.getByRole("button", { name: "Preview clip.mp4" }).parentElement?.style.aspectRatio,
  ).toMatch(/^0\.5625( \/ 1)?$/);
  expect(
    view.getByRole("button", { name: "Preview clip.mp4" }).querySelectorAll(".lucide-play"),
  ).toHaveLength(1);
  expect(view.container.querySelector("video")).toBeNull();
});
