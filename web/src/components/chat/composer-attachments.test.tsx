import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { fireEvent, render, screen, waitFor, within } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { afterEach, expect, it, vi } from "vitest";
import { api } from "@/lib/api";
import { FileContext } from "@/lib/file-context";
import type { ManagedFile } from "@/lib/files";
import { mediaImages } from "@/lib/media-image";
import { Composer } from "./composer";
import { ComposerAttachments } from "./composer-attachments";

afterEach(() => vi.restoreAllMocks());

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
  expect(screen.getByRole("list", { name: "Attached files" }).children).toHaveLength(3);
  const count = screen.getByRole("button", { name: "View all 36 attachments" });
  expect(count.textContent).toBe("+33");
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

it("updates the hidden count and returns to compact chips as attachments are removed", async () => {
  const user = userEvent.setup();
  const files = references(5);
  const remove = vi.fn();
  const view = render(<ComposerAttachments files={files} onRemove={remove} />);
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

it.each([
  { name: "photo.png", mime: "image/png", converted: false },
  { name: "photo.HEIC", mime: "image/heic", converted: true },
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
        converted ? "blob:thumbnail" : `${image.stream_url}&version=current`,
      ),
    );
    expect(meta).toHaveBeenCalledExactlyOnceWith("s", image, expect.any(AbortSignal));
    expect(content).not.toHaveBeenCalled();
    expect(decode).toHaveBeenCalledTimes(converted ? 1 : 0);
    const link = screen.getByRole("button", { name });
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
