import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { fireEvent, render, waitFor } from "@testing-library/react";
import { afterEach, expect, it, vi } from "vitest";
import { api } from "@/lib/api";
import type { ManagedFile } from "@/lib/files";
import { mediaImages } from "@/lib/media-image";
import { FileThumbnail } from "./file-thumbnail";

afterEach(() => {
  vi.restoreAllMocks();
  vi.unstubAllGlobals();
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
