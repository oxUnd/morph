import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { cleanup, fireEvent, render, screen, waitFor, within } from "@testing-library/react";
import { useState } from "react";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { api } from "@/lib/api";
import type { FileManagerContext } from "@/lib/file-context";
import { FileContext } from "@/lib/file-context";
import type { ManagedFile } from "@/lib/files";
import { Markdown } from "./markdown";

it("highlights fenced code and keeps unsupported fences as plain text", async () => {
  const view = render(<Markdown content={"```c\nreturn 1;\n```\n\n```unknown\nreturn 2;\n```"} />);
  await waitFor(() =>
    expect(view.container.querySelector(".syntax-keyword")?.textContent).toBe("return"),
  );
  const blocks = view.container.querySelectorAll("code");
  expect(blocks[0]?.textContent).toBe("return 1;");
  expect(blocks[1]?.textContent).toBe("return 2;");
  expect(blocks[1]?.querySelector("span")).toBeNull();
});

it("wraps chat fences without changing code or document readers", () => {
  const value = `  const path = "${"a".repeat(220)}";`;
  const content = ["```js", value, "```", "", "```", value, "```"].join("\n");
  const view = render(<Markdown content={content} />);
  const blocks = view.container.querySelectorAll("pre");
  expect(blocks).toHaveLength(2);
  for (const block of blocks) {
    expect(block.textContent).toBe(value);
    expect(block.closest('[class*="whitespace-pre-wrap"]')).toBeTruthy();
    expect(block.closest('[class*="overflow-wrap:anywhere"]')).toBeTruthy();
  }
  view.rerender(<Markdown content={content} document />);
  expect(view.container.querySelector('[class*="whitespace-pre-wrap"]')).toBeNull();
});

function Preview({
  client,
  manager,
  content,
  document,
  interactive,
}: {
  client: QueryClient;
  manager: FileManagerContext;
  content: string;
  document?: boolean;
  interactive?: boolean;
}) {
  return (
    <QueryClientProvider client={client}>
      <FileContext value={manager}>
        <Markdown content={content} document={document} interactive={interactive} />
      </FileContext>
    </QueryClientProvider>
  );
}

function Conversation({ client, manager }: { client: QueryClient; manager: FileManagerContext }) {
  const [draft, setDraft] = useState("");
  return (
    <QueryClientProvider client={client}>
      <FileContext value={manager}>
        <Markdown content="![Generated image](image.png)" />
        <input
          aria-label="Draft"
          value={draft}
          onChange={(event) => setDraft(event.target.value)}
        />
      </FileContext>
    </QueryClientProvider>
  );
}

describe("message media stability", () => {
  let client: QueryClient;
  const createUrl = vi.fn();
  const revokeUrl = vi.fn();
  const manager = { sessionId: "session", visible: false, open: vi.fn(), close: vi.fn() };

  beforeEach(() => {
    client = new QueryClient();
    vi.spyOn(api, "fileMediaInfo").mockResolvedValue({
      width: 720,
      height: 1280,
      frame_rate: 30000 / 1001,
      duration_seconds: 14.96,
      has_audio: true,
      audio_codec: "aac",
      video_codec: "h264",
    });
    createUrl.mockReset().mockImplementation(() => `blob:preview-${createUrl.mock.calls.length}`);
    revokeUrl.mockReset();
    vi.stubGlobal(
      "URL",
      class extends URL {
        static createObjectURL = createUrl;
        static revokeObjectURL = revokeUrl;
      },
    );
  });
  afterEach(() => {
    cleanup();
    client.clear();
    vi.unstubAllGlobals();
    vi.restoreAllMocks();
  });

  function seed(path: string, mime: string) {
    const file: ManagedFile = {
      root: "workspace",
      path,
      name: path,
      type: "file",
      mime,
      size_bytes: 100,
      modified_at: 123,
    };
    client.setQueryData(["file", "session", `session:${path}`, "meta"], file);
    client.setQueryData(
      ["file", "session", `session:${path}`, "content", 123],
      new Blob(["media"], { type: mime }),
    );
  }

  it("keeps an existing image and blob URL while a draft is typed", async () => {
    seed("image.png", "image/png");
    render(<Conversation client={client} manager={manager} />);
    fireEvent.click(await screen.findByRole("button", { name: "image.png Preview" }));
    const image = await screen.findByRole("img", { name: "Generated image" });
    const input = screen.getByRole("textbox", { name: "Draft" });
    input.focus();
    for (const value of ["A", "A draft", "A draft with 中文", "A draft with 中文输入"]) {
      fireEvent.change(input, { target: { value } });
      expect(screen.getByRole("img", { name: "Generated image" })).toBe(image);
      expect(document.activeElement).toBe(input);
    }
    expect(createUrl).toHaveBeenCalledOnce();
    expect(revokeUrl).not.toHaveBeenCalled();
  });

  it("preserves media playback when the surrounding message grows", async () => {
    seed("clip.mp4", "video/mp4");
    const view = render(
      <Preview client={client} manager={manager} content="![Generated clip](clip.mp4)" />,
    );
    fireEvent.click(await screen.findByRole("button", { name: "clip.mp4 Preview" }));
    await waitFor(() => expect(view.container.querySelector("video")).not.toBeNull());
    const video = view.container.querySelector("video") as HTMLVideoElement;
    video.currentTime = 12;
    for (let index = 1; index <= 40; index += 1) {
      view.rerender(
        <Preview
          client={client}
          manager={manager}
          content={`![Generated clip](clip.mp4)\n\n${"More explanation. ".repeat(index)}`}
        />,
      );
      expect(view.container.querySelector("video")).toBe(video);
      expect(video.currentTime).toBe(12);
    }
    expect(createUrl).toHaveBeenCalledOnce();
    expect(revokeUrl).not.toHaveBeenCalled();
  });

  it("updates the preview and releases the old blob when the actual file changes", async () => {
    seed("first.png", "image/png");
    seed("second.png", "image/png");
    const view = render(
      <Preview client={client} manager={manager} content="![Image](first.png)" />,
    );
    fireEvent.click(await screen.findByRole("button", { name: "first.png Preview" }));
    const first = await screen.findByRole("img", { name: "Image" });
    const previousUrl = first.getAttribute("src");
    view.rerender(<Preview client={client} manager={manager} content="![Image](second.png)" />);
    await waitFor(() =>
      expect(screen.getByRole("img", { name: "Image" }).getAttribute("src")).not.toBe(previousUrl),
    );
    expect(createUrl).toHaveBeenCalledTimes(2);
    expect(revokeUrl).toHaveBeenCalledWith(previousUrl);
  });

  it("reuses aged cached bytes and refreshes when metadata identifies a new file version", async () => {
    seed("image.png", "image/png");
    const cached = client.getQueryData<Blob>([
      "file",
      "session",
      "session:image.png",
      "content",
      123,
    ]);
    client.setQueryData(["file", "session", "session:image.png", "content", 123], cached, {
      updatedAt: Date.now() - 60_000,
    });
    const download = vi
      .spyOn(api, "fileContent")
      .mockResolvedValue(new Blob(["updated"], { type: "image/png" }));
    render(<Preview client={client} manager={manager} content="![Image](image.png)" />);
    fireEvent.click(await screen.findByRole("button", { name: "image.png Preview" }));
    const image = await screen.findByRole("img", { name: "Image" });
    const previousUrl = image.getAttribute("src");
    expect(download).not.toHaveBeenCalled();
    const metadata = client.getQueryData<ManagedFile>([
      "file",
      "session",
      "session:image.png",
      "meta",
    ]);
    client.setQueryData(["file", "session", "session:image.png", "meta"], {
      ...metadata,
      version: "updated-version",
    });
    await waitFor(() =>
      expect(screen.getByRole("img", { name: "Image" }).getAttribute("src")).not.toBe(previousUrl),
    );
    expect(download).toHaveBeenCalledOnce();
    expect(revokeUrl).toHaveBeenCalledWith(previousUrl);
  });

  it("keeps file links focused and media mounted when the file panel changes", async () => {
    seed("image.png", "image/png");
    const content = "![Generated image](image.png)\n\n[Source](source.md)";
    const view = render(<Preview client={client} manager={manager} content={content} />);
    fireEvent.click(await screen.findByRole("button", { name: "image.png Preview" }));
    const image = await screen.findByRole("img", { name: "Generated image" });
    const link = screen.getByRole("button", { name: "Source" });
    link.focus();
    view.rerender(
      <Preview client={client} manager={{ ...manager, visible: true }} content={content} />,
    );
    expect(screen.getByRole("img", { name: "Generated image" })).toBe(image);
    expect(screen.getByRole("button", { name: "Source" })).toBe(link);
    expect(document.activeElement).toBe(link);
    expect(createUrl).toHaveBeenCalledOnce();
    expect(revokeUrl).not.toHaveBeenCalled();
  });

  it("renders an ordinary video link as a collapsed card with actual specifications", async () => {
    seed("clip.mp4", "video/mp4");
    const view = render(
      <Preview client={client} manager={manager} content="[**修正版视频**](clip.mp4)" />,
    );
    expect(await screen.findByRole("button", { name: "clip.mp4 Preview" })).toBeTruthy();
    expect(view.container.querySelector('[data-media-card="video"]')).toBeTruthy();
    expect(screen.getByText("修正版视频")).toBeTruthy();
    expect(view.container.querySelector("video")).toBeNull();
    fireEvent.click(screen.getByRole("button", { name: "clip.mp4 Preview" }));
    expect(await screen.findByText("9:16")).toBeTruthy();
    expect(screen.getByText("720 × 1280")).toBeTruthy();
    expect(screen.getByText("29.97 fps")).toBeTruthy();
    expect(screen.getByText("14.96 s")).toBeTruthy();
    expect(screen.getByText("AAC audio")).toBeTruthy();
    expect(screen.getByText("H.264")).toBeTruthy();
    expect(view.container.querySelector("video")?.autoplay).toBe(false);
  });

  it("uses the same image card for ordinary local image links", async () => {
    seed("image.png", "image/png");
    const view = render(
      <Preview client={client} manager={manager} content="[Portrait](image.png)" />,
    );
    expect(await screen.findByRole("button", { name: "image.png Preview" })).toBeTruthy();
    expect(view.container.querySelector('[data-media-card="image"]')).toBeTruthy();
  });

  it.each([
    ["mp3", "audio/mpeg"],
    ["wav", "audio/wav"],
    ["m4a", "audio/mp4"],
    ["ogg", "audio/ogg"],
    ["aac", "audio/aac"],
    ["flac", "audio/flac"],
    ["opus", "audio/ogg"],
    ["weba", "audio/webm"],
  ])("renders ordinary %s links as playable audio cards", async (extension, mime) => {
    const path = `song.${extension}`;
    const file: ManagedFile = {
      root: "workspace",
      path,
      name: path,
      type: "file",
      mime,
      size_bytes: 64 * 1024 * 1024,
      modified_at: 123,
      stream_url: `/api/sessions/session/files/content?path=${path}`,
    };
    vi.spyOn(api, "fileMeta").mockResolvedValue(file);
    const download = vi.spyOn(api, "fileContent");
    const view = render(
      <Preview client={client} manager={manager} content={`[**Soundtrack**](${path})`} />,
    );
    await waitFor(() => expect(view.container.querySelector("audio")).toBeTruthy());
    expect(view.container.querySelector('[data-media-card="audio"]')).toBeTruthy();
    expect(view.container.querySelector("audio")?.preload).toBe("none");
    expect(view.container.querySelector("audio")?.autoplay).toBe(false);
    expect(screen.getByText("Soundtrack")).toBeTruthy();
    fireEvent.click(screen.getByRole("button", { name: `Audio actions for ${file.name}` }));
    fireEvent.click(screen.getByRole("button", { name: "Open file" }));
    expect(manager.open).toHaveBeenCalledWith(file);
    expect(download).not.toHaveBeenCalled();
  });

  it("preserves playing audio across streaming message and panel updates", async () => {
    const file: ManagedFile = {
      root: "workspace",
      path: "song.mp3",
      name: "song.mp3",
      type: "file",
      mime: "audio/mpeg",
      size_bytes: 100,
      modified_at: 123,
      stream_url: "/audio.mp3",
    };
    vi.spyOn(api, "fileMeta").mockResolvedValue(file);
    const view = render(
      <Preview
        client={client}
        manager={manager}
        content="[Soundtrack](morph-file://workspace/song.mp3)"
      />,
    );
    await waitFor(() => expect(view.container.querySelector("audio")).toBeTruthy());
    const player = view.container.querySelector("audio") as HTMLAudioElement;
    player.currentTime = 12;
    for (let index = 1; index <= 40; index++) {
      view.rerender(
        <Preview
          client={client}
          manager={{ ...manager, visible: !!(index % 2) }}
          content={`[Soundtrack](morph-file://workspace/song.mp3)\n\n${"More explanation. ".repeat(index)}`}
        />,
      );
      expect(view.container.querySelector("audio")).toBe(player);
      expect(player.currentTime).toBe(12);
    }
  });
});

describe("Markdown table media", () => {
  let client: QueryClient;
  const manager = { sessionId: "session", visible: false, open: vi.fn(), close: vi.fn() };

  beforeEach(() => {
    client = new QueryClient();
    manager.open.mockClear();
  });

  afterEach(() => {
    cleanup();
    client.clear();
    vi.restoreAllMocks();
  });

  it.each([false, true])(
    "keeps table media as named file links without fetching previews (document: %s)",
    (document) => {
      const metadata = vi.spyOn(api, "fileMeta");
      const content = vi.spyOn(api, "fileContent");
      const mediaInfo = vi.spyOn(api, "fileMediaInfo");
      const view = render(
        <Preview
          client={client}
          manager={manager}
          document={document}
          content={[
            "| Card | [**Header image**](header.png) | Notes |",
            "| --- | --- | --- |",
            "| Portrait | ![Front view](portrait.jpg) | Full length |",
            "| Video | [Film](clip.mp4) | 24 fps |",
            "| Audio | [Soundtrack](morph-file://output/song.wav) | Stereo |",
            "| Generated | [Result](/api/artifacts/art_example) | Final |",
            "| Unnamed | ![](folder/side.png) | Side view |",
            "| Source | [Website](https://example.com) | External |",
          ].join("\n")}
        />,
      );
      const table = within(screen.getByRole("table"));
      for (const [name, reference] of [
        ["Header image", { path: "header.png" }],
        ["Front view", { path: "portrait.jpg" }],
        ["Film", { path: "clip.mp4" }],
        ["Soundtrack", { root: "output", path: "song.wav" }],
        ["Result", { path: "", artifact: "art_example" }],
        ["side.png", { path: "folder/side.png" }],
      ] as const) {
        fireEvent.click(table.getByRole("button", { name }));
        expect(manager.open).toHaveBeenLastCalledWith(reference);
      }
      expect(table.getByRole("link", { name: "Website" }).getAttribute("href")).toBe(
        "https://example.com",
      );
      expect(table.getByText("Full length")).toBeTruthy();
      expect(view.container.querySelector("[data-media-card], img, video, audio")).toBeNull();
      expect(metadata).not.toHaveBeenCalled();
      expect(content).not.toHaveBeenCalled();
      expect(mediaInfo).not.toHaveBeenCalled();
      expect(client.getQueryCache().getAll()).toHaveLength(0);
    },
  );

  it("keeps cards outside a table while using file links inside it", async () => {
    vi.spyOn(api, "fileMeta").mockResolvedValue({
      root: "workspace",
      path: "portrait.jpg",
      name: "portrait.jpg",
      type: "file",
      mime: "image/jpeg",
      size_bytes: 100,
      modified_at: 123,
    });
    const view = render(
      <Preview
        client={client}
        manager={manager}
        content={[
          "[Before table](portrait.jpg)",
          "",
          "| File |",
          "| --- |",
          "| [Inside table](portrait.jpg) |",
          "",
          "![After table](portrait.jpg)",
        ].join("\n")}
      />,
    );
    await waitFor(() =>
      expect(view.container.querySelectorAll('[data-media-card="image"]')).toHaveLength(2),
    );
    const table = screen.getByRole("table");
    fireEvent.click(within(table).getByRole("button", { name: "Inside table" }));
    expect(manager.open).toHaveBeenLastCalledWith({ path: "portrait.jpg" });
    expect(table.querySelector("[data-media-card]")).toBeNull();
  });

  it("renders linked images as a single compact link in table cells", () => {
    const view = render(
      <Preview
        client={client}
        manager={manager}
        content={[
          "| Local | External |",
          "| --- | --- |",
          "| [![Portrait](thumb.jpg)](full.jpg) | [![Docs](https://example.com/thumb.png)](https://example.com/docs) |",
        ].join("\n")}
      />,
    );
    const button = screen.getByRole("button", { name: "Portrait" });
    fireEvent.click(button);
    expect(manager.open).toHaveBeenCalledWith({ path: "full.jpg" });
    expect(screen.getAllByRole("button")).toHaveLength(1);
    expect(screen.getAllByRole("link")).toHaveLength(1);
    expect(screen.getByRole("link", { name: "Docs" }).getAttribute("href")).toBe(
      "https://example.com/docs",
    );
    expect(view.container.querySelector("img, button button, a a")).toBeNull();
  });

  it("uses a compact external image link without a file manager", () => {
    const view = render(
      <Markdown
        content={[
          "| Image |",
          "| --- |",
          "| ![Reference](https://example.com/image.png) |",
          "",
          "![Outside](https://example.com/outside.png)",
        ].join("\n")}
      />,
    );
    const link = within(screen.getByRole("table")).getByRole("link", { name: "Reference" });
    expect(link.getAttribute("href")).toBe("https://example.com/image.png");
    expect(link.getAttribute("target")).toBe("_blank");
    expect(view.container.querySelectorAll("img")).toHaveLength(1);
    expect(screen.getByRole("img", { name: "Outside" })).toBeTruthy();
  });

  it("preserves noninteractive table rendering", () => {
    const view = render(
      <Preview
        client={client}
        manager={manager}
        interactive={false}
        content={[
          "| File | Image |",
          "| --- | --- |",
          "| [Film](clip.mp4) | ![Portrait](portrait.jpg) |",
        ].join("\n")}
      />,
    );
    expect(screen.getByText("Film")).toBeTruthy();
    expect(screen.getByText("Portrait")).toBeTruthy();
    expect(view.container.querySelector("button, a, img, video, audio")).toBeNull();
  });
});
