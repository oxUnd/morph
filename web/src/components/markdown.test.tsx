import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { cleanup, fireEvent, render, screen, waitFor } from "@testing-library/react";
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

function Preview({
  client,
  manager,
  content,
}: {
  client: QueryClient;
  manager: FileManagerContext;
  content: string;
}) {
  return (
    <QueryClientProvider client={client}>
      <FileContext value={manager}>
        <Markdown content={content} />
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
});
