import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { cleanup, fireEvent, render, screen, waitFor, within } from "@testing-library/react";
import { afterEach, expect, it, vi } from "vitest";
import { Markdown } from "@/components/markdown";
import { SessionStreamsProvider } from "@/components/sessions/session-streams-provider";
import { api } from "@/lib/api";
import { FileBaseContext, FileContext } from "@/lib/file-context";
import { FileManagerProvider, FilesButton } from "./file-manager-provider";
import { FilePanel } from "./file-panel";
import { FilePreview } from "./file-preview";

afterEach(() => {
  cleanup();
  vi.restoreAllMocks();
});

it("routes old and canonical Markdown links into the manager without changing external links", () => {
  const open = vi.fn();
  render(
    <FileContext value={{ sessionId: "s", visible: false, open, close: vi.fn() }}>
      <FileBaseContext value={{ root: "workspace", path: "demo/report.md" }}>
        <Markdown
          content={
            "[page](page.html) [file](file:///workspace/a.md) [output](morph-file://output/a.json) [external](https://example.com)"
          }
        />
      </FileBaseContext>
    </FileContext>,
  );
  fireEvent.click(screen.getByRole("button", { name: "page" }));
  expect(open).toHaveBeenLastCalledWith({ root: "workspace", path: "demo/page.html" });
  fireEvent.click(screen.getByRole("button", { name: "file" }));
  expect(open).toHaveBeenLastCalledWith({ path: "/workspace/a.md" });
  fireEvent.click(screen.getByRole("button", { name: "output" }));
  expect(open).toHaveBeenLastCalledWith({ root: "output", path: "a.json" });
  expect(screen.getByRole("link", { name: "external" }).getAttribute("href")).toBe(
    "https://example.com",
  );
});

it("browses real directory results and closes the panel", async () => {
  const file = {
    root: "workspace" as const,
    path: "demo",
    name: "demo",
    type: "directory" as const,
    mime: "application/octet-stream",
    size_bytes: 0,
    modified_at: 1,
  };
  vi.spyOn(api, "listFiles").mockResolvedValue({
    ...file,
    path: "",
    items: [file],
    has_more: false,
    offset: 0,
    limit: 200,
  });
  render(
    <QueryClientProvider
      client={new QueryClient({ defaultOptions: { queries: { retry: false } } })}
    >
      <SessionStreamsProvider>
        <FileManagerProvider sessionId="s">
          <FilesButton />
        </FileManagerProvider>
      </SessionStreamsProvider>
    </QueryClientProvider>,
  );
  fireEvent.click(screen.getByRole("button", { name: "Files" }));
  fireEvent.click(await screen.findByRole("button", { name: "demo" }));
  await waitFor(() =>
    expect(api.listFiles).toHaveBeenLastCalledWith("s", { root: "workspace", path: "demo" }, 0),
  );
  fireEvent.click(screen.getByRole("button", { name: "Close files" }));
  expect(screen.queryByRole("complementary", { name: "File manager" })).toBeNull();
});

it("shows distinct creation and modification times in each file row and keeps it selectable", async () => {
  const file = {
    root: "output" as const,
    path: "clip.mp4",
    name: "clip.mp4",
    type: "file" as const,
    mime: "video/mp4",
    size_bytes: 2048,
    created_at: 1796601600,
    modified_at: 1796688000,
  };
  vi.spyOn(api, "listFiles").mockResolvedValue({
    ...file,
    items: [file, { ...file, path: "old.mp4", name: "old.mp4", created_at: null, modified_at: 0 }],
    has_more: false,
    offset: 0,
    limit: 200,
  });
  const select = vi.fn();
  render(
    <QueryClientProvider client={new QueryClient()}>
      <FilePanel sessionId="s" selected={null} onSelect={select} onClose={vi.fn()} />
    </QueryClientProvider>,
  );
  const row = await screen.findByRole("button", { name: "clip.mp4" });
  expect(within(row).getByText("Created")).toBeTruthy();
  expect(within(row).getByText("Modified")).toBeTruthy();
  const description = document.getElementById(row.getAttribute("aria-describedby") ?? "");
  expect(description?.textContent).toContain("Created");
  expect(description?.textContent).toContain("Modified");
  expect(Array.from(row.querySelectorAll("time"), (time) => time.dateTime)).toEqual([
    "2026-12-07T00:00:00.000Z",
    "2026-12-08T00:00:00.000Z",
  ]);
  const unknown = screen.getByRole("button", { name: "old.mp4" });
  expect(unknown.querySelector("time")).toBeNull();
  expect(within(unknown).getByTitle("Created time unavailable").textContent).toBe("—");
  expect(within(unknown).getByTitle("Modified time unavailable").textContent).toBe("—");
  fireEvent.click(row.querySelector("time") as HTMLTimeElement);
  expect(select).toHaveBeenCalledWith(file);
});

it("previews generated HTML in a sandbox and provides its source", async () => {
  const file = {
    root: "workspace" as const,
    path: "demo/page.html",
    name: "page.html",
    type: "file" as const,
    mime: "text/html",
    size_bytes: 20,
    modified_at: 1,
  };
  vi.spyOn(api, "fileMeta").mockResolvedValue(file);
  vi.spyOn(api, "fileContent").mockResolvedValue(
    new Blob(["<h1>Generated page</h1>"], { type: "text/html" }),
  );
  vi.spyOn(URL, "createObjectURL").mockReturnValue("blob:html");
  vi.spyOn(URL, "revokeObjectURL").mockImplementation(() => {});
  render(
    <QueryClientProvider client={new QueryClient()}>
      <FilePreview sessionId="s" reference={file} onLocation={vi.fn()} />
    </QueryClientProvider>,
  );
  const frame = await screen.findByTitle("HTML file preview");
  await waitFor(() => expect(frame.getAttribute("srcdoc")).toContain("Generated page"));
  expect(frame.getAttribute("sandbox")).toBe("allow-scripts");
  fireEvent.click(screen.getByRole("button", { name: "Source" }));
  expect(screen.queryByTitle("HTML file preview")).toBeNull();
  expect(screen.getByRole("button", { name: "Download" })).toBeTruthy();
});

it.each([
  { mime: "video/mp4", name: "clip.mp4", tag: "video" },
  { mime: "audio/flac", name: "recording.flac", tag: "audio" },
  { mime: "image/png", name: "large.png", tag: "img" },
])("streams large $mime previews without downloading a Blob", async ({ mime, name, tag }) => {
  const file = {
    root: "workspace" as const,
    path: `uploads/${name}`,
    name,
    type: "file" as const,
    mime,
    size_bytes: 64 * 1024 * 1024,
    modified_at: 1,
    version: "current version",
    stream_url: `/api/sessions/s/files/content?root=workspace&path=uploads%2F${name}`,
  };
  vi.spyOn(api, "fileMeta").mockResolvedValue(file);
  const content = vi.spyOn(api, "fileContent");
  const click = vi.spyOn(HTMLAnchorElement.prototype, "click").mockImplementation(() => {});
  const view = render(
    <QueryClientProvider client={new QueryClient()}>
      <FilePreview sessionId="s" reference={file} onLocation={vi.fn()} />
    </QueryClientProvider>,
  );
  await waitFor(() => expect(view.container.querySelector(tag)).not.toBeNull());
  const media = view.container.querySelector(tag);
  expect(media?.getAttribute("src")).toBe(`${file.stream_url}&version=current%20version`);
  expect(content).not.toHaveBeenCalled();
  if (tag !== "img") {
    expect(media?.hasAttribute("controls")).toBe(true);
    expect(media?.getAttribute("preload")).toBe("metadata");
  }
  fireEvent.click(screen.getByRole("button", { name: "Download" }));
  expect(click).toHaveBeenCalledOnce();
  expect(content).not.toHaveBeenCalled();
  fireEvent.error(media as Element);
  expect(screen.getByRole("alert").textContent).toContain("compatible app");
  expect(screen.getByRole("button", { name: "Download" })).toBeTruthy();
});

it("resizes the open file manager without remounting or reloading a playing video", async () => {
  const file = {
    root: "workspace" as const,
    path: "clip.mp4",
    name: "clip.mp4",
    type: "file" as const,
    mime: "video/mp4",
    size_bytes: 1024,
    modified_at: 1,
    stream_url: "/api/sessions/s/files/content?root=workspace&path=clip.mp4",
  };
  const meta = vi.spyOn(api, "fileMeta").mockResolvedValue(file);
  const content = vi.spyOn(api, "fileContent");
  const view = render(
    <QueryClientProvider
      client={new QueryClient({ defaultOptions: { queries: { retry: false } } })}
    >
      <SessionStreamsProvider>
        <FileManagerProvider sessionId="s">
          <Markdown content="[clip](morph-file://workspace/clip.mp4)" />
        </FileManagerProvider>
      </SessionStreamsProvider>
    </QueryClientProvider>,
  );
  fireEvent.click(screen.getByRole("button", { name: "clip" }));
  await waitFor(() => expect(view.container.querySelector("video")).not.toBeNull());
  const video = view.container.querySelector("video") as HTMLVideoElement;
  video.currentTime = 8;
  const handle = screen.getByRole("separator", { name: "Resize file manager" });
  const before = Number(handle.getAttribute("aria-valuenow"));
  fireEvent.keyDown(handle, { key: "ArrowLeft" });
  expect(Number(handle.getAttribute("aria-valuenow"))).toBe(before + 16);
  expect(view.container.querySelector("video")).toBe(video);
  expect(video.currentTime).toBe(8);
  expect(meta).toHaveBeenCalledTimes(1);
  expect(content).not.toHaveBeenCalled();
});
