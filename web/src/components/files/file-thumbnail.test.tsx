import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { fireEvent, render, waitFor } from "@testing-library/react";
import { afterEach, expect, it, vi } from "vitest";
import { api } from "@/lib/api";
import type { ManagedFile } from "@/lib/files";
import { FileThumbnail } from "./file-thumbnail";

afterEach(() => {
  vi.restoreAllMocks();
  vi.unstubAllGlobals();
});

it.each([
  { mime: "image/png", name: "image.png", tag: "img" },
  { mime: "video/mp4", name: "clip.mp4", tag: "video" },
])(
  "lazily streams $mime thumbnails and falls back after media errors",
  async ({ mime, name, tag }) => {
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
    const view = render(
      <QueryClientProvider client={new QueryClient()}>
        <FileThumbnail sessionId="s" file={file} />
      </QueryClientProvider>,
    );
    expect(meta).not.toHaveBeenCalled();
    enter?.([{ isIntersecting: true }] as IntersectionObserverEntry[], {} as IntersectionObserver);
    await waitFor(() => expect(view.container.querySelector(tag)).not.toBeNull());
    const media = view.container.querySelector(tag) as HTMLElement;
    expect(media.getAttribute("src")).toContain(`${file.stream_url}&version=current`);
    expect(content).not.toHaveBeenCalled();
    if (tag === "video") {
      expect(media.hasAttribute("autoplay")).toBe(false);
      expect(media.getAttribute("preload")).toBe("metadata");
    }
    enter?.([{ isIntersecting: false }] as IntersectionObserverEntry[], {} as IntersectionObserver);
    await waitFor(() => expect(view.container.querySelector(tag)).toBeNull());
    expect(media.hasAttribute("src")).toBe(false);
    enter?.([{ isIntersecting: true }] as IntersectionObserverEntry[], {} as IntersectionObserver);
    await waitFor(() => expect(view.container.querySelector(tag)).not.toBeNull());
    fireEvent.error(view.container.querySelector(tag) as HTMLElement);
    expect(view.container.querySelector(tag)).toBeNull();
    expect(view.container.querySelector("svg")).not.toBeNull();
  },
);
