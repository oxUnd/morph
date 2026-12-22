import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { act, fireEvent, render, screen, waitFor, within } from "@testing-library/react";
import { afterEach, describe, expect, it, vi } from "vitest";
import { api } from "@/lib/api";
import { CanvasContext } from "@/lib/canvas-context";
import { FileContext } from "@/lib/file-context";
import type { ManagedFile } from "@/lib/files";
import { mediaImages } from "@/lib/media-image";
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

describe("file media card", () => {
  it.each(["image/png", "video/mp4"])(
    "shows nearby %s specifications while its large preview stays unloaded",
    async (mime) => {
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
      const video = mime.startsWith("video/");
      const selected = {
        ...file,
        path: video ? "clip.mp4" : "cat.png",
        name: video ? "clip.mp4" : "cat.png",
        mime,
        size_bytes: 64 * 1024 * 1024,
        generation: undefined,
        stream_url: "/api/sessions/s/files/content?path=media",
      };
      vi.spyOn(api, "fileMeta").mockResolvedValue(selected);
      const decode = vi
        .spyOn(mediaImages, "decode")
        .mockResolvedValue(new Blob(["cover"], { type: "image/jpeg" }));
      vi.spyOn(URL, "createObjectURL").mockReturnValue("blob:poster");
      vi.spyOn(URL, "revokeObjectURL").mockImplementation(() => {});
      const download = vi.spyOn(api, "fileContent");
      const details = vi.spyOn(api, "fileMediaInfo").mockResolvedValue({
        width: 720,
        height: 1280,
        ...(video ? { frame_rate: 30000 / 1001, duration_seconds: 14.96, has_audio: false } : {}),
      });
      const client = new QueryClient();
      const view = render(
        <QueryClientProvider client={client}>
          <FileMedia sessionId="s" reference={selected} alt="Portrait" />
        </QueryClientProvider>,
      );
      const preview = await screen.findByRole("button", { name: `${selected.name} Preview` });
      expect(details).not.toHaveBeenCalled();
      expect(decode).not.toHaveBeenCalled();
      act(() => enter());
      expect(await screen.findByText("9:16")).toBeTruthy();
      expect(screen.getByText("720 × 1280")).toBeTruthy();
      expect(preview.getAttribute("aria-expanded")).toBe("false");
      expect(download).not.toHaveBeenCalled();
      expect(view.container.querySelector("video")).toBeNull();
      if (video) {
        const cover = screen.getByRole("button", { name: "clip.mp4 Expand video" });
        await waitFor(() =>
          expect(cover.querySelector("img")?.getAttribute("src")).toBe("blob:poster"),
        );
        expect(decode).toHaveBeenCalledWith(
          expect.objectContaining({ kind: "video", size: 256 }),
          expect.any(AbortSignal),
        );
        fireEvent.click(cover);
        expect(view.container.querySelector("video")?.autoplay).toBe(false);
        fireEvent.click(cover);
        expect(view.container.querySelector("video")).toBeNull();
        expect(screen.getByText("29.97 fps")).toBeTruthy();
        expect(screen.getByText("No audio")).toBeTruthy();
      } else expect(screen.queryByText(/fps/)).toBeNull();
      client.clear();
    },
  );

  it.each(["workspace", "output"] as const)(
    "uses the same collapsed image card for %s files without generation metadata",
    async (root) => {
      const selected: ManagedFile = {
        ...file,
        root,
        size_bytes: 3 * 1024 * 1024,
        generation: undefined,
        stream_url: `/api/sessions/s/files/content?root=${root}&path=cat.png`,
      };
      vi.spyOn(api, "fileMeta").mockResolvedValue(selected);
      const content = vi.spyOn(api, "fileContent");
      const open = vi.fn();
      const attach = vi.fn();
      const client = new QueryClient();
      render(
        <QueryClientProvider client={client}>
          <FileContext value={{ sessionId: "s", visible: false, open, close: vi.fn(), attach }}>
            <FileMedia sessionId="s" reference={selected} alt="Edited portrait" />
          </FileContext>
        </QueryClientProvider>,
      );
      const preview = await screen.findByRole("button", { name: "cat.png Preview" });
      expect(preview.getAttribute("aria-expanded")).toBe("false");
      expect(screen.queryByRole("img")).toBeNull();
      expect(screen.getByText("Edited portrait")).toBeTruthy();
      expect(screen.getByText("PNG · 3.0 MB")).toBeTruthy();
      expect(screen.queryByRole("button", { name: "View generation prompt" })).toBeNull();
      const useInMessage = screen.getByRole("button", { name: "Use cat.png in next message" });
      expect(useInMessage.querySelector(".lucide-message-circle-plus")).not.toBeNull();
      fireEvent.click(useInMessage);
      expect(attach).toHaveBeenCalledWith(selected);
      expect(open).not.toHaveBeenCalled();
      fireEvent.click(preview);
      const image = await screen.findByRole("img", { name: "Edited portrait" });
      expect(image.getAttribute("src")).toBe(selected.stream_url);
      fireEvent.click(image);
      expect(open).toHaveBeenCalledWith(selected);
      fireEvent.click(screen.getByRole("button", { name: "cat.png Hide" }));
      expect(screen.queryByRole("img")).toBeNull();
      expect(content).not.toHaveBeenCalled();
      client.clear();
    },
  );

  it.each([
    { extension: "wav", mime: "audio/wav" },
    { extension: "mp3", mime: "audio/mpeg" },
    { extension: "ogg", mime: "audio/ogg" },
  ])(
    "shows file actions and opens the prompt on demand without preloading $extension audio",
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
      const open = vi.fn();
      const attach = vi.fn();
      const addFile = vi.fn().mockResolvedValue(undefined);
      const view = render(
        <QueryClientProvider client={new QueryClient()}>
          <CanvasContext value={{ visible: false, open: vi.fn(), close: vi.fn(), addFile }}>
            <FileContext value={{ sessionId: "s", visible: false, open, close: vi.fn(), attach }}>
              <FileMedia sessionId="s" reference={selected} alt="Generated audio" generated />
            </FileContext>
          </CanvasContext>
        </QueryClientProvider>,
      );
      expect(view.container.querySelector("audio")).toBeNull();
      await waitFor(() =>
        expect(view.container.querySelector("audio")?.getAttribute("src")).toBe(
          selected.stream_url,
        ),
      );
      expect(view.container.querySelector("audio")?.controls).toBe(false);
      expect(screen.getByRole("button", { name: `Play ${selected.name}` })).toBeTruthy();
      expect(content).not.toHaveBeenCalled();
      expect(view.container.querySelector('[data-media-card="audio"]')).toBeTruthy();
      expect(view.container.querySelector("audio")?.preload).toBe("none");
      expect(view.container.querySelector("audio")?.autoplay).toBe(false);
      const player = view.container.querySelector("audio");
      const card = within(view.container);
      expect(screen.queryByText('A narrator says "Hello."')).toBeNull();
      const prompt = card.getByRole("button", { name: "View generation prompt" });
      expect(prompt.textContent).toBe("Generation prompt");
      fireEvent.click(prompt);
      expect(screen.getByRole("dialog", { name: "Generation prompt" }).textContent).toContain(
        selected.generation?.prompt,
      );
      fireEvent.click(screen.getByRole("button", { name: "Close generation prompt" }));
      expect(screen.queryByText('A narrator says "Hello."')).toBeNull();
      fireEvent.click(card.getByRole("button", { name: "Open file" }));
      expect(open).toHaveBeenCalledWith(selected);
      fireEvent.click(card.getByRole("button", { name: `Add ${selected.name} to canvas` }));
      expect(addFile).toHaveBeenCalledWith(selected);
      fireEvent.click(card.getByRole("button", { name: `Use ${selected.name} in next message` }));
      expect(attach).toHaveBeenCalledWith(selected);
      expect(view.container.querySelector("audio")).toBe(player);
      expect(content).not.toHaveBeenCalled();
    },
  );

  it("keeps the prompt action on generated audio when the prompt is unavailable", async () => {
    const selected: ManagedFile = {
      ...file,
      path: "voice.mp3",
      name: "voice.mp3",
      mime: "audio/mpeg",
      stream_url: "/voice.mp3",
      generation: undefined,
    };
    vi.spyOn(api, "fileMeta").mockResolvedValue(selected);
    render(
      <QueryClientProvider client={new QueryClient()}>
        <FileMedia sessionId="s" reference={selected} alt="Voice" generated />
      </QueryClientProvider>,
    );
    fireEvent.click(await screen.findByRole("button", { name: "View generation prompt" }));
    expect(screen.getByText("The generation prompt is unavailable for this file.")).toBeTruthy();
  });

  it("opens the prompt on demand for audio without a stream URL", async () => {
    const selected: ManagedFile = {
      ...file,
      path: "song.wav",
      name: "song.wav",
      mime: "audio/wav",
      generation: { prompt: "Soft piano", tool: "audio_gen" },
    };
    vi.spyOn(api, "fileMeta").mockResolvedValue(selected);
    const content = vi.spyOn(api, "fileContent");
    render(
      <QueryClientProvider client={new QueryClient()}>
        <FileMedia sessionId="s" reference={selected} alt="Song" />
      </QueryClientProvider>,
    );
    const prompt = await screen.findByRole("button", { name: "View generation prompt" });
    expect(screen.queryByText("Soft piano")).toBeNull();
    expect(screen.getByRole("button", { name: "song.wav Preview" })).toBeTruthy();
    fireEvent.click(prompt);
    expect(screen.getByRole("dialog", { name: "Generation prompt" }).textContent).toContain(
      "Soft piano",
    );
    expect(content).not.toHaveBeenCalled();
  });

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
    { mime: "image/png", size: 10, loadsThumbnail: true, generated: true },
    { mime: "image/png", size: 3 * 1024 * 1024, loadsThumbnail: false, generated: true },

    { mime: "image/png", size: 10, loadsThumbnail: true, generated: false },
    { mime: "image/png", size: 3 * 1024 * 1024, loadsThumbnail: false, generated: false },
  ])(
    "loads a nearby thumbnail only for small supported images: $mime / $size / generated=$generated",
    async ({ mime, size, loadsThumbnail, generated }) => {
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
      const selected = {
        ...file,
        mime,
        size_bytes: size,
        generation: generated ? file.generation : undefined,
        stream_url: "/api/sessions/s/files/content?root=output&path=cat.png",
      };
      client.setQueryData(["file", "s", "output:cat.png", "meta"], selected);
      const view = render(
        <QueryClientProvider client={client}>
          <FileMedia sessionId="s" reference={selected} alt="A cat" generated={generated} />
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
          <FileMedia sessionId="s" reference={file} alt="Generated cat" />
        </FileContext>
      </QueryClientProvider>,
    );
    expect(screen.queryByRole("img")).toBeNull();
    expect(
      screen.getByRole("button", { name: /cat.png.*Preview/ }).getAttribute("aria-expanded"),
    ).toBe("false");
    const prompt = screen.getByRole("button", { name: "View generation prompt" });
    expect(prompt.textContent).toBe("Generation prompt");
    expect(prompt.title).toBe("Generation prompt");
    fireEvent.click(prompt);
    expect(screen.getByRole("dialog", { name: "Generation prompt" }).textContent).toContain(
      file.generation?.prompt,
    );
    fireEvent.click(screen.getByRole("button", { name: "Close generation prompt" }));
    fireEvent.click(screen.getByRole("button", { name: "Use cat.png in next message" }));
    expect(attach).toHaveBeenCalledWith(file);
    expect(client.getQueryData(["file", "s", "output:cat.png", "content", 1])).toBeUndefined();
  });
});

it("keeps file actions visible and reserves audio information for metadata", async () => {
  const selected: ManagedFile = {
    ...file,
    path: "voice.wav",
    name: "voice.wav",
    mime: "audio/wav",
    size_bytes: 25 * 1024 * 1024,
    stream_url: "/voice.wav",
    generation: undefined,
  };
  vi.spyOn(api, "fileMeta").mockResolvedValue(selected);
  const client = new QueryClient();
  client.setQueryData(["file-media", "s", "output:voice.wav", 1], {
    duration_seconds: 90,
    audio_sample_rate: 48000,
    audio_channels: 2,
    audio_codec: "pcm_s24le",
    audio_bit_depth: 24,
  });
  const open = vi.fn();
  const attach = vi.fn();
  const view = render(
    <QueryClientProvider client={client}>
      <FileContext value={{ sessionId: "s", visible: false, open, close: vi.fn(), attach }}>
        <FileMedia sessionId="s" reference={selected} alt="Voiceover" />
      </FileContext>
    </QueryClientProvider>,
  );
  expect(await screen.findByText("1:30")).toBeTruthy();
  expect(screen.getByRole("slider", { name: "Seek voice.wav" }).getAttribute("max")).toBe("90");
  expect(screen.getByRole("button", { name: "Open file" })).toBeTruthy();
  expect(screen.queryByRole("button", { name: "View generation prompt" })).toBeNull();
  expect(screen.queryByText("Prompt")).toBeNull();
  const player = view.container.querySelector("audio");
  fireEvent.click(screen.getByRole("button", { name: "voice.wav media details" }));
  const details = screen.getByRole("dialog", { name: "Media information" });
  expect(within(details).queryByRole("button", { name: "Open file" })).toBeNull();
  expect(screen.getByText("24-bit")).toBeTruthy();
  expect(screen.getByText("Stereo")).toBeTruthy();
  fireEvent.click(screen.getByRole("button", { name: "Use voice.wav in next message" }));
  expect(attach).toHaveBeenCalledWith(selected);
  expect(screen.getByRole("button", { name: "Open file" })).toBeTruthy();
  expect(view.container.querySelector("audio")).toBe(player);
});
