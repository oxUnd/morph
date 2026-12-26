import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { act, fireEvent, render, screen, waitFor, within } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { afterEach, beforeEach, expect, it, vi } from "vitest";
import { api } from "@/lib/api";
import { FileContext } from "@/lib/file-context";
import type { ManagedFile } from "@/lib/files";
import { mediaImages } from "@/lib/media-image";
import { Composer } from "./composer";
import { ComposerAttachments } from "./composer-attachments";

let resizeAttachments: (width: number) => void;

beforeEach(() => {
  let availableWidth = 480;
  const observers = new Set<() => void>();
  vi.stubGlobal(
    "ResizeObserver",
    class {
      private callback: () => void;
      constructor(callback: ResizeObserverCallback) {
        this.callback = () => callback([], this as unknown as ResizeObserver);
      }
      observe() {
        observers.add(this.callback);
      }
      disconnect() {
        observers.delete(this.callback);
      }
    },
  );
  const bounds = HTMLElement.prototype.getBoundingClientRect;
  vi.spyOn(HTMLElement.prototype, "getBoundingClientRect").mockImplementation(function (
    this: HTMLElement,
  ) {
    const width = this.querySelector(':scope > [aria-label="Attached files"]')
      ? availableWidth
      : this.matches("span.min-w-40")
        ? 160
        : this.matches("span.w-16")
          ? 64
          : this.matches("span.tabular-nums")
            ? Math.max(40, (this.textContent?.length ?? 0) * 7 + 18)
            : null;
    return width === null ? bounds.call(this) : { ...bounds.call(this), width };
  });
  const computedStyle = window.getComputedStyle;
  vi.spyOn(window, "getComputedStyle").mockImplementation((element, pseudo) => {
    const style = computedStyle(element, pseudo);
    if (!element.querySelector(':scope > [aria-label="Attached files"]')) return style;
    return new Proxy(style, {
      get(target, property) {
        return property === "columnGap" ? "8px" : Reflect.get(target, property);
      },
    });
  });
  resizeAttachments = (width) => {
    act(() => {
      availableWidth = width;
      for (const observer of [...observers]) observer();
    });
  };
});

afterEach(() => {
  vi.restoreAllMocks();
  vi.unstubAllGlobals();
});

function references(count: number) {
  return Array.from({ length: count }, (_, index) => ({
    id: `reference-${index}`,
    file: {
      root: "output" as const,
      path: `reference-${index}.png`,
      name: `reference-${index}.png`,
      type: "file" as const,
      mime: "image/png",
      size_bytes: 100,
      modified_at: 1,
    },
  }));
}

it("opens all reference images from the count without changing the draft or sending", async () => {
  const user = userEvent.setup();
  const files = references(36);
  const open = vi.fn(),
    change = vi.fn(),
    send = vi.fn();
  render(
    <FileContext value={{ sessionId: "s", visible: false, open, close: vi.fn() }}>
      <Composer
        value="Keep this draft"
        onChange={change}
        running={false}
        sending={false}
        stopping={false}
        onSend={send}
        onStop={vi.fn()}
        files={files}
      />
    </FileContext>,
  );
  expect(screen.getByRole("list", { name: "Attached files" }).children).toHaveLength(6);
  const count = screen.getByRole("button", { name: "View all 36 attachments" });
  expect(count.textContent).toBe("+30");
  expect(screen.queryByRole("dialog")).toBeNull();
  await user.click(count);
  const gallery = within(screen.getByRole("dialog", { name: "All attachments" }));
  expect(gallery.getByRole("list", { name: "All attached files" }).children).toHaveLength(36);
  await user.keyboard("{Escape}");
  expect(screen.queryByRole("dialog")).toBeNull();
  expect(document.activeElement).toBe(count);
  await user.click(count);
  await user.click(screen.getByRole("button", { name: "reference-35.png" }));
  expect(open).toHaveBeenCalledExactlyOnceWith(files[35]?.file);
  expect(screen.queryByRole("dialog")).toBeNull();
  expect(screen.getByRole("textbox").textContent).toBe("Keep this draft");
  expect(change).not.toHaveBeenCalled();
  expect(send).not.toHaveBeenCalled();
  await user.click(count);
  await user.click(count);
  expect(screen.queryByRole("dialog")).toBeNull();
});

it("updates the hidden count and closes the grid when remaining attachments fit", async () => {
  const user = userEvent.setup();
  const files = references(5);
  const remove = vi.fn();
  const view = render(<ComposerAttachments files={files} onRemove={remove} />);
  resizeAttachments(256);
  await user.click(screen.getByRole("button", { name: "View all 5 attachments" }));
  await user.click(
    within(screen.getByRole("dialog")).getByRole("button", { name: "Remove reference-4.png" }),
  );
  expect(remove).toHaveBeenCalledExactlyOnceWith("reference-4");
  view.rerender(<ComposerAttachments files={files.slice(0, 4)} onRemove={remove} />);
  expect(screen.getByRole("button", { name: "View all 4 attachments" }).textContent).toBe("+1");
  expect(screen.getByRole("list", { name: "All attached files" }).children).toHaveLength(4);
  view.rerender(<ComposerAttachments files={files.slice(0, 3)} onRemove={remove} />);
  expect(screen.queryByRole("dialog")).toBeNull();
  expect(screen.queryByRole("button", { name: /View all/ })).toBeNull();
  expect(screen.getByRole("list", { name: "Attached files" }).children).toHaveLength(3);
  view.rerender(<ComposerAttachments files={files} onRemove={remove} />);
  expect(screen.queryByRole("dialog")).toBeNull();
  view.rerender(<ComposerAttachments files={[]} onRemove={remove} />);
  expect(screen.queryByRole("list", { name: "Attached files" })).toBeNull();
});

it("fills the available width, reserves the count and responds to container resizing", async () => {
  const user = userEvent.setup();
  const files = references(16);
  const view = render(<ComposerAttachments files={files} />);
  expect(screen.getByRole("list", { name: "Attached files" }).children).toHaveLength(6);
  expect(screen.getByRole("button", { name: "View all 16 attachments" }).textContent).toBe("+10");
  resizeAttachments(760);
  expect(screen.getByRole("list", { name: "Attached files" }).children).toHaveLength(10);
  expect(screen.getByRole("button", { name: "View all 16 attachments" }).textContent).toBe("+6");
  await user.click(screen.getByRole("button", { name: "View all 16 attachments" }));
  resizeAttachments(1144);
  expect(screen.getByRole("list", { name: "Attached files" }).children).toHaveLength(16);
  expect(screen.queryByRole("button", { name: /View all/ })).toBeNull();
  expect(screen.queryByRole("dialog")).toBeNull();
  resizeAttachments(112);
  expect(screen.getByRole("list", { name: "Attached files" }).children).toHaveLength(1);
  expect(screen.getByRole("button", { name: "View all 16 attachments" }).textContent).toBe("+15");
  resizeAttachments(111);
  expect(screen.queryByRole("list", { name: "Attached files" })).toBeNull();
  expect(screen.getByRole("button", { name: "View all 16 attachments" }).textContent).toBe("+16");
  await user.click(screen.getByRole("button", { name: "View all 16 attachments" }));
  expect(screen.getByRole("list", { name: "All attached files" }).children).toHaveLength(16);
  view.rerender(<ComposerAttachments files={[]} />);
  expect(screen.queryByRole("dialog")).toBeNull();
});

it.each([
  { name: "photo.png", mime: "image/png", converted: false },
  { name: "photo.HEIC", mime: "image/heic", converted: true },
  { name: "recording.mov", mime: "video/quicktime", converted: true },
  { name: "voice.mp3", mime: "audio/mpeg", converted: true },
])(
  "previews attached $name without changing the draft or sending it",
  async ({ name, mime, converted }) => {
    const image: ManagedFile = {
      root: "output",
      path: name,
      name,
      type: "file",
      mime,
      size_bytes: 1024,
      modified_at: 1,
      version: "current",
      stream_url: `/api/sessions/s/files/content?root=output&path=${name}`,
    };
    const document: ManagedFile = {
      ...image,
      path: "notes.txt",
      name: "notes.txt",
      mime: "text/plain",
    };
    const meta = vi.spyOn(api, "fileMeta").mockResolvedValue(image);
    const content = vi.spyOn(api, "fileContent");
    const decode = vi
      .spyOn(mediaImages, "decode")
      .mockResolvedValue(new Blob(["cover"], { type: "image/jpeg" }));
    vi.spyOn(URL, "createObjectURL").mockReturnValue("blob:thumbnail");
    const revoke = vi.spyOn(URL, "revokeObjectURL").mockImplementation(() => {});
    const open = vi.fn(),
      remove = vi.fn(),
      change = vi.fn(),
      send = vi.fn();
    const client = new QueryClient();
    const view = render(
      <QueryClientProvider client={client}>
        <FileContext value={{ sessionId: "s", visible: false, open, close: vi.fn() }}>
          <Composer
            sessionId="s"
            value="Keep this draft"
            onChange={change}
            running={false}
            sending={false}
            stopping={false}
            onSend={send}
            onStop={vi.fn()}
            files={[
              { id: "image", file: image },
              { id: "document", file: document },
            ]}
            onRemoveFile={remove}
          />
        </FileContext>
      </QueryClientProvider>,
    );
    await waitFor(() =>
      expect(view.container.querySelector("img")?.getAttribute("src")).toBe(
        converted ? "blob:thumbnail" : `${image.stream_url}&version=current&thumbnail=512`,
      ),
    );
    expect(meta).toHaveBeenCalledExactlyOnceWith("s", image, expect.any(AbortSignal));
    expect(content).not.toHaveBeenCalled();
    expect(decode).toHaveBeenCalledTimes(converted ? 1 : 0);
    const link = screen.getByRole("button", { name });
    if (mime.startsWith("video/")) {
      expect(decode).toHaveBeenCalledWith(
        expect.objectContaining({ kind: "video", size: 256 }),
        expect.any(AbortSignal),
      );
      expect(within(link).getByText("MOV · 1.0 KB")).toBeTruthy();
    }
    expect(screen.getByRole("button", { name: "notes.txt" })).toBeTruthy();
    fireEvent.click(view.container.querySelector("img") as HTMLImageElement);
    expect(open).toHaveBeenCalledWith(image);
    fireEvent.error(view.container.querySelector("img") as HTMLImageElement);
    expect(view.container.querySelector("img")).toBeNull();
    expect(screen.getByRole("button", { name })).toBe(link);
    fireEvent.click(screen.getByRole("button", { name: `Remove ${name}` }));
    expect(remove).toHaveBeenCalledExactlyOnceWith("image");
    expect(screen.getByRole("textbox").textContent).toBe("Keep this draft");
    expect(change).not.toHaveBeenCalled();
    expect(send).not.toHaveBeenCalled();
    view.unmount();
    if (converted) expect(revoke).toHaveBeenCalledWith("blob:thumbnail");
    client.clear();
  },
);

it("keeps long video names accessible when space runs out and expands the row on resize", async () => {
  const user = userEvent.setup();
  const files = references(2).map(({ id, file }, index) => {
    const name = index ? "Screen recording of the final animation for review.mov" : "draft.mov";
    return { id, file: { ...file, name, path: name, mime: "video/quicktime" } };
  });
  render(<ComposerAttachments files={files} />);
  const row = screen.getByRole("list", { name: "Attached files" });
  expect(within(row).getAllByText("MOV · 100 B")).toHaveLength(2);
  expect(within(row).queryByRole("button", { name: /Remove/ })).toBeNull();
  resizeAttachments(210);
  expect(row.children).toHaveLength(1);
  const count = screen.getByRole("button", { name: "View all 2 attachments" });
  expect(count.textContent).toBe("+1");
  await user.click(count);
  expect(
    within(screen.getByRole("dialog")).getByRole("button", { name: files[1].file.name }),
  ).toBeTruthy();
  resizeAttachments(328);
  expect(screen.queryByRole("dialog")).toBeNull();
  expect(row.children).toHaveLength(2);
});
