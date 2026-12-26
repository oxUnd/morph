import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { act, fireEvent, render, waitFor } from "@testing-library/react";
import { StrictMode } from "react";
import { afterEach, expect, it, vi } from "vitest";
import { CanvasFile } from "@/components/canvas/canvas-file";
import { api } from "@/lib/api";
import type { ManagedFile } from "@/lib/files";
import { mediaImages } from "@/lib/media-image";
import { ThumbnailCache } from "@/lib/thumbnail-cache";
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
    expect(view.container.querySelector("img")?.getAttribute("src")).toBe(
      `${file.stream_url}&thumbnail=512`,
    ),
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
    } else
      expect(media.getAttribute("src")).toBe(`${file.stream_url}&version=current&thumbnail=512`);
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

it("reuses versioned Canvas images across viewport remounts and evicts the oldest bytes", async () => {
  vi.stubGlobal("IntersectionObserver", undefined);
  const cache = new ThumbnailCache(6);
  const fetchImage = vi.fn(async () => new Response("abc"));
  vi.stubGlobal("fetch", fetchImage);
  const create = vi.spyOn(URL, "createObjectURL").mockReturnValue("blob:cached");
  const revoke = vi.spyOn(URL, "revokeObjectURL").mockImplementation(() => {});
  const client = new QueryClient();
  const file: ManagedFile = {
    root: "output",
    path: "x.png",
    name: "x.png",
    type: "file",
    mime: "image/png",
    size_bytes: 4786895,
    modified_at: 1,
    stream_url: "/api/sessions/s/files/content?path=x.png",
  };
  const metadata = vi.spyOn(api, "fileMeta");
  async function show(version: string) {
    metadata.mockResolvedValue({ ...file, version });
    const view = render(
      <QueryClientProvider client={client}>
        <FileThumbnail sessionId="s" file={{ ...file, version }} imageCache={cache} />
      </QueryClientProvider>,
    );
    await waitFor(() =>
      expect(view.container.querySelector("img")?.getAttribute("src")).toBe("blob:cached"),
    );
    view.unmount();
  }
  for (const version of ["one", "two", "one", "three", "two"]) await show(version);
  expect(fetchImage).toHaveBeenCalledTimes(4);
  expect(fetchImage).toHaveBeenCalledWith(
    expect.stringContaining("&version=one&thumbnail=512"),
    expect.anything(),
  );
  expect(metadata).toHaveBeenCalledTimes(3);
  expect(create).toHaveBeenCalledTimes(4);
  expect(revoke).toHaveBeenCalledTimes(2);
  cache.clear();
  expect(revoke).toHaveBeenCalledTimes(4);
  client.clear();
});

it("keeps one canvas image and source through repeated intersection changes", async () => {
  let report: (inside: boolean) => void = () => {};
  vi.stubGlobal(
    "IntersectionObserver",
    class {
      constructor(callback: IntersectionObserverCallback) {
        report = (inside) =>
          callback(
            [{ isIntersecting: inside }] as IntersectionObserverEntry[],
            this as unknown as IntersectionObserver,
          );
      }
      observe() {}
      disconnect() {}
    },
  );
  const cache = new ThumbnailCache();
  const client = new QueryClient();
  const file: ManagedFile = {
    root: "output",
    path: "art.png",
    name: "art.png",
    type: "file",
    mime: "image/png",
    size_bytes: 4786895,
    modified_at: 1,
    version: "first",
    stream_url: "/api/sessions/s/files/content?path=art.png",
  };
  const meta = vi.spyOn(api, "fileMeta").mockResolvedValue(file);
  const load = vi.fn(async () => new Response("abc"));
  vi.stubGlobal("fetch", load);
  const create = vi.spyOn(URL, "createObjectURL").mockReturnValue("blob:art");
  const revoke = vi.spyOn(URL, "revokeObjectURL").mockImplementation(() => {});
  const view = render(
    <QueryClientProvider client={client}>
      <FileThumbnail sessionId="s" file={file} imageCache={cache} />
    </QueryClientProvider>,
  );
  expect(meta).not.toHaveBeenCalled();
  act(() => report(true));
  await waitFor(() => expect(view.container.querySelector("img")?.src).toBe("blob:art"));
  const image = view.container.querySelector("img");
  for (const inside of [false, true, false, true]) {
    act(() => report(inside));
    expect(view.container.querySelector("img")).toBe(image);
    expect(image?.getAttribute("src")).toBe("blob:art");
  }
  expect(meta).toHaveBeenCalledTimes(1);
  expect(load).toHaveBeenCalledTimes(1);
  expect(create).toHaveBeenCalledTimes(1);
  expect(revoke).not.toHaveBeenCalled();
  view.unmount();
  expect(image?.hasAttribute("src")).toBe(false);
  cache.clear();
  expect(revoke).toHaveBeenCalledTimes(1);
  client.clear();
});

it("keeps a shared object URL valid for every live card during cache eviction", async () => {
  const cache = new ThumbnailCache(3);
  vi.stubGlobal(
    "fetch",
    vi.fn(async () => new Response("abc")),
  );
  const create = vi.spyOn(URL, "createObjectURL").mockReturnValue("blob:first");
  const revoke = vi.spyOn(URL, "revokeObjectURL").mockImplementation(() => {});
  const signal = new AbortController().signal;
  const data = await cache.load("a", signal);
  if (!data) throw new Error("Expected an image");
  const a = cache.acquire("a", data);
  const b = cache.acquire("a", data);
  expect(a.src).toBe(b.src);
  expect(create).toHaveBeenCalledTimes(1);
  await cache.load("b", signal);
  expect(cache.peek("a")).toBeUndefined();
  a.release();
  cache.clear();
  expect(revoke).not.toHaveBeenCalled();
  b.release();
  expect(revoke).toHaveBeenCalledExactlyOnceWith("blob:first");
});
