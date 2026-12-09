import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { act, fireEvent, render, screen, waitFor } from "@testing-library/react";
import { afterEach, describe, expect, it, vi } from "vitest";
import { api } from "@/lib/api";
import { FileContext } from "@/lib/file-context";
import type { ManagedFile } from "@/lib/files";
import { FileMedia } from "./file-link";

const file: ManagedFile = {
  root: "output",
  path: "cat.png",
  name: "cat.png",
  type: "file",
  mime: "image/png",
  size_bytes: 10,
  modified_at: 1,
  generation: { prompt: "A watercolor orange cat beside a red cup", tool: "img_gen" },
};

afterEach(() => {
  vi.restoreAllMocks();
  vi.unstubAllGlobals();
});

describe("generated file card", () => {
  it.each([
    { extension: "wav", mime: "audio/wav" },
    { extension: "mp3", mime: "audio/mpeg" },
    { extension: "ogg", mime: "audio/ogg" },
  ])(
    "streams generated $extension audio after expanding its preview",
    async ({ extension, mime }) => {
      const selected: ManagedFile = {
        ...file,
        path: `speech.${extension}`,
        name: `speech.${extension}`,
        mime,
        stream_url: `/api/sessions/s/files/content?root=output&path=speech.${extension}`,
        generation: { prompt: 'A narrator says "Hello."', tool: "audio_gen" },
      };
      vi.spyOn(api, "fileMeta").mockResolvedValue(selected);
      const content = vi.spyOn(api, "fileContent");
      const view = render(
        <QueryClientProvider client={new QueryClient()}>
          <FileMedia sessionId="s" reference={selected} alt="Generated audio" generated />
        </QueryClientProvider>,
      );
      expect(view.container.querySelector("audio")).toBeNull();
      fireEvent.click(await screen.findByRole("button", { name: `${selected.name} Preview` }));
      await waitFor(() =>
        expect(view.container.querySelector("audio")?.getAttribute("src")).toBe(
          selected.stream_url,
        ),
      );
      expect(view.container.querySelector("audio")?.controls).toBe(true);
      expect(content).not.toHaveBeenCalled();
      fireEvent.click(screen.getByRole("button", { name: `${selected.name} Hide` }));
      expect(view.container.querySelector("audio")).toBeNull();
    },
  );

  it("streams a large generated video only after expanding its preview", async () => {
    const selected: ManagedFile = {
      ...file,
      path: "clip.mp4",
      name: "clip.mp4",
      mime: "video/mp4",
      size_bytes: 64 * 1024 * 1024,
      stream_url: "/api/sessions/s/files/content?root=output&path=clip.mp4",
    };
    vi.spyOn(api, "fileMeta").mockResolvedValue(selected);
    const content = vi.spyOn(api, "fileContent");
    const view = render(
      <QueryClientProvider client={new QueryClient()}>
        <FileMedia sessionId="s" reference={selected} alt="Generated video" generated />
      </QueryClientProvider>,
    );
    const preview = await screen.findByRole("button", { name: "clip.mp4 Preview" });
    expect(view.container.querySelector("video")).toBeNull();
    fireEvent.click(preview);
    await waitFor(() =>
      expect(view.container.querySelector("video")?.getAttribute("src")).toBe(selected.stream_url),
    );
    expect(content).not.toHaveBeenCalled();
    fireEvent.click(screen.getByRole("button", { name: "clip.mp4 Hide" }));
    expect(view.container.querySelector("video")).toBeNull();
  });

  it.each([
    { mime: "image/png", size: 10, loadsThumbnail: true },
    { mime: "image/png", size: 3 * 1024 * 1024, loadsThumbnail: false },
    { mime: "video/mp4", size: 10, loadsThumbnail: false },
  ])(
    "loads a nearby thumbnail only for small supported images: $mime / $size",
    async ({ mime, size, loadsThumbnail }) => {
      let enter = () => {};
      vi.stubGlobal(
        "IntersectionObserver",
        class {
          constructor(callback: (entries: { isIntersecting: boolean }[]) => void) {
            enter = () => callback([{ isIntersecting: true }]);
          }
          observe() {}
          disconnect() {}
        },
      );
      vi.stubGlobal(
        "URL",
        class extends URL {
          static createObjectURL() {
            return "blob:thumbnail";
          }
          static revokeObjectURL() {}
        },
      );
      const content = vi
        .spyOn(api, "fileContent")
        .mockResolvedValue(new Blob(["image"], { type: mime }));
      const client = new QueryClient();
      const selected = { ...file, mime, size_bytes: size };
      client.setQueryData(["file", "s", "output:cat.png", "meta"], selected);
      const view = render(
        <QueryClientProvider client={client}>
          <FileMedia sessionId="s" reference={selected} alt="A cat" generated />
        </QueryClientProvider>,
      );
      expect(content).not.toHaveBeenCalled();
      act(() => enter());
      if (loadsThumbnail) {
        await waitFor(() =>
          expect(view.container.querySelector("img")?.getAttribute("src")).toBe("blob:thumbnail"),
        );
        expect(content).toHaveBeenCalledOnce();
      } else {
        expect(content).not.toHaveBeenCalled();
        expect(view.container.querySelector("img,video")).toBeNull();
      }
      expect(
        screen.getByRole("button", { name: /cat.png.*Preview/ }).getAttribute("aria-expanded"),
      ).toBe("false");
      client.clear();
    },
  );

  it("starts collapsed, exposes the exact prompt and reuses the file without opening it", async () => {
    const client = new QueryClient();
    client.setQueryData(["file", "s", "output:cat.png", "meta"], file);
    const attach = vi.fn();
    render(
      <QueryClientProvider client={client}>
        <FileContext
          value={{ sessionId: "s", visible: false, open: vi.fn(), close: vi.fn(), attach }}
        >
          <FileMedia sessionId="s" reference={file} alt="Generated cat" generated />
        </FileContext>
      </QueryClientProvider>,
    );
    expect(screen.queryByRole("img")).toBeNull();
    expect(
      screen.getByRole("button", { name: /cat.png.*Preview/ }).getAttribute("aria-expanded"),
    ).toBe("false");
    const prompt = screen.getByRole("button", { name: "View generation prompt" });
    expect(
      document.getElementById(prompt.getAttribute("aria-describedby") ?? "")?.textContent,
    ).toContain(file.generation?.prompt);
    fireEvent.click(screen.getByRole("button", { name: "Use cat.png in next message" }));
    expect(attach).toHaveBeenCalledWith(file);
    expect(client.getQueryData(["file", "s", "output:cat.png", "content", 1])).toBeUndefined();
  });
});
