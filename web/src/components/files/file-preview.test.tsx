import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { act, fireEvent, render, screen, waitFor } from "@testing-library/react";
import { afterEach, beforeEach, expect, it, vi } from "vitest";
import { api } from "@/lib/api";
import type { ManagedFile } from "@/lib/files";
import { mediaImages } from "@/lib/media-image";
import { FilePreview } from "./file-preview";

afterEach(() => vi.restoreAllMocks());
beforeEach(() => {
  vi.spyOn(api, "fileMediaInfo").mockRejectedValue(new Error("Details unavailable"));
});

const source = Array.from({ length: 80 }, (_, line) => `source line ${line + 1}`).join("\n");

it.each([
  { name: "portrait.png", mime: "image/png", width: 1776, height: 2368, ratio: "3:4" },
  { name: "movie.mp4", mime: "video/mp4", width: 720, height: 1280, ratio: "9:16" },
])(
  "shows the same actual media details in the $name viewer",
  async ({ name, mime, width, height, ratio }) => {
    vi.mocked(api.fileMediaInfo).mockResolvedValue({
      width,
      height,
      frame_rate: 24,
      duration_seconds: 14.96,
      video_codec: "h264",
      audio_codec: "aac",
      has_audio: true,
    });
    const view = preview(name, mime, "media");
    expect(await screen.findByText(ratio)).toBeTruthy();
    expect(screen.getByRole("note", { name: `${name} media details` }).textContent).toContain(
      `${width} × ${height}`,
    );
    expect(screen.getByRole("button", { name: "Download" })).toBeTruthy();
    if (mime.startsWith("video/")) {
      expect(screen.getByText("24 fps")).toBeTruthy();
      expect(screen.getByText("14.96 s")).toBeTruthy();
      fireEvent.click(screen.getByRole("button", { name: "Media information" }));
      expect(await screen.findByText("H.264")).toBeTruthy();
      expect(screen.getByText("AAC audio")).toBeTruthy();
      expect(view.container.querySelector("video")?.autoplay).toBe(false);
    } else expect(screen.queryByText(/fps/)).toBeNull();
  },
);

it("uses native image dimensions when header details are unavailable", async () => {
  preview("native.png", "image/png", "image");
  const image = await screen.findByRole("img", { name: "native.png" });
  Object.defineProperties(image, { naturalWidth: { value: 1200 }, naturalHeight: { value: 800 } });
  fireEvent.load(image);
  expect(await screen.findByText("3:2")).toBeTruthy();
  expect(screen.getByText("1200 × 800")).toBeTruthy();
  expect(screen.getByRole("button", { name: "Download" })).toBeTruthy();
  expect(screen.queryByRole("alert")).toBeNull();
});

it("keeps shared Canvas dimensions separate from private managed-file metadata", async () => {
  const file: ManagedFile = {
    root: "workspace",
    path: "photo.png",
    name: "Shared photo",
    type: "file",
    mime: "image/png",
    size_bytes: 10,
    modified_at: 1,
  };
  vi.spyOn(api, "canvasFile").mockResolvedValue(new Blob(["image"], { type: "image/png" }));
  vi.spyOn(URL, "createObjectURL").mockReturnValue("blob:shared");
  vi.spyOn(URL, "revokeObjectURL").mockImplementation(() => {});
  const client = new QueryClient();
  client.setQueryData(["file-media", "s", "workspace:photo.png", 1], { width: 1776, height: 2368 });
  render(
    <QueryClientProvider client={client}>
      <FilePreview
        sessionId="s"
        reference={file}
        canvasFile={{ itemId: "shared-card", file }}
        onLocation={vi.fn()}
      />
    </QueryClientProvider>,
  );
  const image = await screen.findByRole("img", { name: file.name });
  Object.defineProperties(image, { naturalWidth: { value: 160 }, naturalHeight: { value: 90 } });
  fireEvent.load(image);
  expect(await screen.findByText("16:9")).toBeTruthy();
  expect(screen.queryByText("3:4")).toBeNull();
  expect(api.fileMediaInfo).not.toHaveBeenCalled();
  client.clear();
});

function preview(
  name: string,
  mime: string,
  text: string,
  blob = new Blob([text], { type: mime }),
) {
  const file = {
    root: "workspace" as const,
    path: `project/${name}`,
    name,
    type: "file" as const,
    mime,
    size_bytes: text.length,
    modified_at: 1,
  };
  vi.spyOn(api, "fileMeta").mockResolvedValue(file);
  vi.spyOn(api, "fileContent").mockResolvedValue(blob);
  vi.spyOn(URL, "createObjectURL").mockReturnValue("blob:preview");
  vi.spyOn(URL, "revokeObjectURL").mockImplementation(() => {});
  return render(
    <QueryClientProvider client={new QueryClient()}>
      <FilePreview sessionId="s" reference={file} onLocation={vi.fn()} />
    </QueryClientProvider>,
  );
}

it("highlights source files by extension and leaves text logs uncolored", async () => {
  const view = preview("main.c", "application/octet-stream", "return 42;");
  await waitFor(() =>
    expect(view.container.querySelector(".syntax-keyword")?.textContent).toBe("return"),
  );
  expect(view.container.querySelector("code")?.textContent).toBe("return 42;");
  view.unmount();
  const log = preview("output.log", "text/plain", "return 42;");
  await waitFor(() => expect(log.container.querySelector("code")?.textContent).toBe("return 42;"));
  expect(log.container.querySelector(".syntax-keyword")).toBeNull();
});

it("keeps SVG images in the native media preview", async () => {
  const file = {
    root: "workspace" as const,
    path: "drawing.svg",
    name: "drawing.svg",
    type: "file" as const,
    mime: "image/svg+xml",
    size_bytes: 128,
    modified_at: 1,
    stream_url: "/api/sessions/s/files/content?root=workspace&path=drawing.svg",
  };
  vi.spyOn(api, "fileMeta").mockResolvedValue(file);
  const content = vi.spyOn(api, "fileContent");
  render(
    <QueryClientProvider client={new QueryClient()}>
      <FilePreview sessionId="s" reference={file} onLocation={vi.fn()} />
    </QueryClientProvider>,
  );
  expect((await screen.findByRole("img", { name: file.name })).getAttribute("src")).toBe(
    file.stream_url,
  );
  expect(screen.queryByRole("status", { name: "Loading preview" })).toBeNull();
  expect(content).not.toHaveBeenCalled();
});

it.each([
  { name: "main.c", mime: "application/octet-stream", switchSource: false },
  { name: "data.json", mime: "application/json", switchSource: false },
  { name: "page.html", mime: "text/html", switchSource: true },
  { name: "readme.md", mime: "text/markdown", switchSource: true },
])(
  "reads the entire $name without folding it as chat output",
  async ({ name, mime, switchSource }) => {
    const view = preview(name, mime, source);
    if (switchSource) fireEvent.click(await screen.findByRole("button", { name: "Source" }));
    await waitFor(() => expect(view.container.querySelector("code")?.textContent).toBe(source));
    expect(screen.getByRole("region", { name: `${name} contents` })).toBeTruthy();
    expect(screen.queryByRole("button", { name: /Show full output|Show less/ })).toBeNull();
    expect(screen.getByRole("button", { name: `Copy ${name.toLowerCase()}` })).toBeTruthy();
  },
);

it("reads complete fenced code in a Markdown document and its source view", async () => {
  const text = `# Document\n\n\`\`\`c\n${source}\n\`\`\`\n\nEnd of document`;
  const view = preview("readme.md", "text/markdown", text);
  await screen.findByText("End of document");
  expect(view.container.querySelector("code")?.textContent).toBe(source);
  expect(screen.queryByRole("button", { name: /Show full output|Show less/ })).toBeNull();
  fireEvent.click(screen.getByRole("button", { name: "Source" }));
  await waitFor(() => expect(view.container.querySelector("code")?.textContent).toBe(text));
  fireEvent.click(screen.getByRole("button", { name: "Preview" }));
  await screen.findByText("End of document");
  expect(view.container.querySelector("code")?.textContent).toBe(source);
});

it("waits for the actual file text before mounting an HTML frame", async () => {
  const text = "<h1>Ready document</h1>";
  const blob = new Blob([text], { type: "text/html" });
  let completeRead = (_value: string) => {};
  const pending = new Promise<string>((resolve) => {
    completeRead = resolve;
  });
  const read = vi.spyOn(blob, "text").mockReturnValue(pending);
  const view = preview("page.html", "text/html", text, blob);
  await waitFor(() => expect(read).toHaveBeenCalled());
  expect(screen.getByRole("status", { name: "Loading preview" })).toBeTruthy();
  expect(view.container.querySelector("iframe")).toBeNull();
  act(() => completeRead(text));
  await waitFor(() =>
    expect(screen.getByTitle("HTML file preview").getAttribute("srcdoc")).toContain(text),
  );
});

it("reports a failed text read without leaving an empty or endlessly loading document", async () => {
  const blob = new Blob(["source"], { type: "text/plain" });
  vi.spyOn(blob, "text").mockRejectedValue(new Error("Read failed"));
  preview("source.txt", "text/plain", "source", blob);
  expect((await screen.findByRole("alert")).textContent).toContain("Read failed");
  expect(screen.queryByRole("status", { name: "Loading preview" })).toBeNull();
  expect(screen.getByRole("button", { name: "Download" })).toBeTruthy();
});

it("previews HEIC using a compatible image while downloading the unchanged original", async () => {
  const file = {
    root: "workspace" as const,
    path: "photo.HEIC",
    name: "photo.HEIC",
    type: "file" as const,
    mime: "image/heic",
    size_bytes: 12 * 1024 * 1024,
    modified_at: 1,
    version: "current",
    stream_url: "/api/sessions/s/files/content?root=workspace&path=photo.HEIC",
  };
  vi.spyOn(api, "fileMeta").mockResolvedValue(file);
  vi.spyOn(mediaImages, "decode").mockResolvedValue(new Blob(["jpeg"], { type: "image/jpeg" }));
  vi.spyOn(URL, "createObjectURL").mockReturnValue("blob:heic-preview");
  vi.spyOn(URL, "revokeObjectURL").mockImplementation(() => {});
  const content = vi.spyOn(api, "fileContent");
  const click = vi.spyOn(HTMLAnchorElement.prototype, "click").mockImplementation(() => {});
  render(
    <QueryClientProvider client={new QueryClient()}>
      <FilePreview sessionId="s" reference={file} onLocation={vi.fn()} />
    </QueryClientProvider>,
  );
  const image = await screen.findByRole("img", { name: "photo.HEIC" });
  expect(image.getAttribute("src")).toBe("blob:heic-preview");
  expect(content).not.toHaveBeenCalled();
  fireEvent.click(screen.getByRole("button", { name: "Download" }));
  expect(click).toHaveBeenCalledOnce();
  const download = click.mock.instances[0] as HTMLAnchorElement;
  expect(download.href).not.toContain("render=");
  expect(download.download).toBe("photo.HEIC");
  fireEvent.error(image);
  expect(screen.getByRole("alert").textContent).toContain("in your browser");
});

it("downloads original HEIC bytes even when the compatible preview uses a buffered JPEG", async () => {
  const file = {
    root: "workspace" as const,
    path: "photo.heic",
    name: "photo.heic",
    type: "file" as const,
    mime: "image/heic",
    size_bytes: 12,
    modified_at: 1,
  };
  vi.spyOn(api, "fileMeta").mockResolvedValue(file);
  const decode = vi
    .spyOn(mediaImages, "decode")
    .mockResolvedValue(new Blob(["jpeg"], { type: "image/jpeg" }));
  const content = vi
    .spyOn(api, "fileContent")
    .mockResolvedValue(new Blob(["original HEIC"], { type: "image/heic" }));
  vi.spyOn(URL, "createObjectURL").mockReturnValue("blob:preview");
  vi.spyOn(URL, "revokeObjectURL").mockImplementation(() => {});
  vi.spyOn(HTMLAnchorElement.prototype, "click").mockImplementation(() => {});
  render(
    <QueryClientProvider client={new QueryClient()}>
      <FilePreview sessionId="s" reference={file} onLocation={vi.fn()} />
    </QueryClientProvider>,
  );
  await screen.findByRole("img", { name: "photo.heic" });
  expect(content).not.toHaveBeenCalled();
  expect(decode).toHaveBeenCalledWith(
    expect.objectContaining({ kind: "heif", size: 2048 }),
    expect.any(AbortSignal),
  );
  fireEvent.click(screen.getByRole("button", { name: "Download" }));
  await waitFor(() => expect(content).toHaveBeenCalledExactlyOnceWith("s", file));
});

it.each([
  { name: "broken.png", mime: "image/png", selector: "img" },
  { name: "unsupported.mp4", mime: "video/mp4", selector: "video" },
])(
  "recovers a failed $mime preview and retains the original download",
  async ({ name, mime, selector }) => {
    const view = preview(name, mime, "media");
    await screen.findByRole("button", { name: "Download" });
    await waitFor(() => expect(view.container.querySelector(selector)).toBeTruthy());
    const original = view.container.querySelector(selector);
    fireEvent.error(original as Element);
    expect(screen.getByRole("alert").textContent).toContain("compatible app");
    expect(screen.getByRole("button", { name: "Download" })).toBeTruthy();
    fireEvent.click(screen.getByRole("button", { name: "Retry preview" }));
    await waitFor(() => expect(view.container.querySelector(selector)).toBeTruthy());
    expect(view.container.querySelector(selector)).not.toBe(original);
    expect(screen.queryByRole("alert")).toBeNull();
    expect(api.fileContent).toHaveBeenCalledTimes(2);
  },
);

it("retries unavailable header details without remounting the playing video", async () => {
  const view = preview("movie.mp4", "video/mp4", "media");
  fireEvent.click(await screen.findByRole("button", { name: "Media information" }));
  await screen.findByRole("button", { name: "Retry media details" });
  const video = view.container.querySelector("video");
  vi.mocked(api.fileMediaInfo).mockResolvedValue({
    width: 720,
    height: 1280,
    frame_rate: 29.97,
    video_codec: "h264",
    has_audio: false,
  });
  fireEvent.click(screen.getByRole("button", { name: "Retry media details" }));
  expect(await screen.findByText("No audio")).toBeTruthy();
  expect(view.container.querySelector("video")).toBe(video);
  expect(screen.getAllByText("29.97 fps").length).toBeGreaterThan(0);
});

it("recovers a missing file through metadata retry", async () => {
  const file: ManagedFile = {
    root: "workspace",
    path: "missing.png",
    name: "missing.png",
    type: "file",
    mime: "image/png",
    size_bytes: 10,
    modified_at: 1,
    stream_url: "/preview.png",
  };
  vi.spyOn(api, "fileMeta")
    .mockRejectedValueOnce(new Error("File not found"))
    .mockResolvedValue(file);
  render(
    <QueryClientProvider client={new QueryClient()}>
      <FilePreview sessionId="s" reference={file} onLocation={vi.fn()} />
    </QueryClientProvider>,
  );
  expect((await screen.findByRole("alert")).textContent).toContain("moved, removed");
  fireEvent.click(screen.getByRole("button", { name: "Retry" }));
  expect(await screen.findByRole("img", { name: file.name })).toBeTruthy();
  expect(screen.queryByRole("alert")).toBeNull();
});

it("retries a failed content request while preserving metadata and download actions", async () => {
  const file: ManagedFile = {
    root: "workspace",
    path: "network.png",
    name: "network.png",
    type: "file",
    mime: "image/png",
    size_bytes: 10,
    modified_at: 1,
  };
  vi.spyOn(api, "fileMeta").mockResolvedValue(file);
  vi.spyOn(api, "fileContent")
    .mockRejectedValueOnce(new Error("Network offline"))
    .mockResolvedValue(new Blob(["image"], { type: "image/png" }));
  vi.spyOn(URL, "createObjectURL").mockReturnValue("blob:recovered");
  vi.spyOn(URL, "revokeObjectURL").mockImplementation(() => {});
  render(
    <QueryClientProvider client={new QueryClient()}>
      <FilePreview sessionId="s" reference={file} onLocation={vi.fn()} />
    </QueryClientProvider>,
  );
  expect((await screen.findByRole("alert")).textContent).toContain("Network offline");
  expect(screen.getByRole("button", { name: "Download" })).toBeTruthy();
  fireEvent.click(screen.getByRole("button", { name: "Retry preview" }));
  expect(await screen.findByRole("img", { name: file.name })).toBeTruthy();
  expect(screen.queryByRole("alert")).toBeNull();
});

it("shows audio duration/rate/channels and keeps codecs in media information", async () => {
  vi.mocked(api.fileMediaInfo).mockResolvedValue({
    duration_seconds: 12.5,
    has_audio: true,
    audio_codec: "pcm_s16le",
    audio_sample_rate: 44100,
    audio_channels: 2,
    audio_bit_rate: 1411200,
    audio_bit_depth: 16,
  });
  const view = preview("recording.wav", "audio/wav", "audio");
  expect(await screen.findByText("12.5 s")).toBeTruthy();
  expect(screen.getByText("44.1 kHz")).toBeTruthy();
  expect(screen.getByText("Stereo")).toBeTruthy();
  expect(screen.queryByTitle("Display aspect ratio")).toBeNull();
  expect(view.container.querySelector("audio")?.controls).toBe(false);
  expect(screen.getByRole("button", { name: "Play recording.wav" })).toBeTruthy();
  fireEvent.click(screen.getByRole("button", { name: "Media information" }));
  expect(await screen.findByText("PCM")).toBeTruthy();
  expect(screen.getByText("16-bit")).toBeTruthy();
  expect(screen.getByText("1411.2 kbps")).toBeTruthy();
  expect(screen.queryByText("Dimensions")).toBeNull();
  expect(screen.getByRole("button", { name: "Download" })).toBeTruthy();
});

it("keeps native audio duration when header probing is unavailable", async () => {
  const view = preview("recording.mp3", "audio/mpeg", "audio");
  await waitFor(() => expect(view.container.querySelector("audio")).toBeTruthy());
  const player = view.container.querySelector("audio") as HTMLAudioElement;
  Object.defineProperty(player, "duration", { value: 12.5 });
  fireEvent.loadedMetadata(player);
  expect(await screen.findByText("12.5 s")).toBeTruthy();
  expect(screen.queryByText(/kHz|Stereo|Mono/)).toBeNull();
});
