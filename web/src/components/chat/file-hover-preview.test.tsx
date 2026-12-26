import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { act, fireEvent, render, screen, waitFor, within } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { type ReactNode, useState } from "react";
import { afterEach, beforeEach, expect, it, vi } from "vitest";
import { FileMedia } from "@/components/files/file-link";
import { api } from "@/lib/api";
import { FileContext } from "@/lib/file-context";
import { fileMention } from "@/lib/file-mentions";
import type { ManagedFile } from "@/lib/files";
import { mediaImages } from "@/lib/media-image";
import { messageWithFiles } from "@/lib/message-files";
import { UserMessageBody } from "./chat-message";
import { Composer } from "./composer";

const video: ManagedFile = {
  root: "workspace",
  path: "uploads/take 2.mov",
  name: "take 2.mov",
  mime: "video/quicktime",
  type: "file",
  size_bytes: 5000,
  modified_at: 1,
  version: "v2",
  stream_url: "/api/sessions/s/files/content?path=uploads%2Ftake%202.mov",
};
const image: ManagedFile = {
  ...video,
  root: "output",
  name: "cover.png",
  path: "cover.png",
  mime: "image/png",
  stream_url: "/api/sessions/s/files/content?path=cover.png",
};
const token = fileMention(video.name, video);

beforeEach(() => {
  // jsdom has no layout. Supply a visible viewport for Radix's detached anchor check.
  vi.spyOn(HTMLElement.prototype, "getBoundingClientRect").mockImplementation(
    () => new DOMRect(30, 40, 180, 40),
  );
  vi.spyOn(document.documentElement, "clientWidth", "get").mockReturnValue(1024);
  vi.spyOn(document.documentElement, "clientHeight", "get").mockReturnValue(760);
  vi.stubGlobal(
    "ResizeObserver",
    class {
      observe() {}
      unobserve() {}
      disconnect() {}
    },
  );
  vi.spyOn(api, "listMentionFiles").mockResolvedValue({
    items: [video, image],
    uploads: 1,
    artifacts: 1,
    has_more: false,
  });
  vi.spyOn(api, "fileMeta").mockImplementation(async (_, reference) =>
    reference.path === image.path ? image : video,
  );
  vi.spyOn(api, "fileMediaInfo").mockResolvedValue({
    width: 720,
    height: 1280,
    duration_seconds: 10,
  });
  vi.spyOn(mediaImages, "decode").mockResolvedValue(new Blob(["poster"]));
  vi.spyOn(URL, "createObjectURL").mockReturnValue("blob:poster");
  vi.spyOn(URL, "revokeObjectURL").mockImplementation(() => {});
  vi.spyOn(HTMLMediaElement.prototype, "play").mockResolvedValue();
});
afterEach(() => {
  vi.restoreAllMocks();
  vi.unstubAllGlobals();
});

function show(children: ReactNode) {
  const open = vi.fn();
  const view = render(
    <QueryClientProvider client={new QueryClient()}>
      <FileContext value={{ sessionId: "s", visible: false, open, close: vi.fn() }}>
        {children}
      </FileContext>
    </QueryClientProvider>,
  );
  return { ...view, open };
}
function Draft({ initial = "", send }: { initial?: string; send: () => Promise<void> }) {
  const [value, onChange] = useState(initial);
  return (
    <Composer
      sessionId="s"
      value={value}
      onChange={onChange}
      files={[{ id: "img", file: image }]}
      running={false}
      sending={false}
      stopping={false}
      onSend={send}
      onStop={vi.fn()}
    />
  );
}
function trigger(parent: HTMLElement) {
  const element = parent.querySelector<HTMLElement>("[data-hover-preview-trigger]");
  if (!element) throw new Error("Missing media trigger");
  return element;
}
const card = () => screen.findByRole("dialog", { name: "File preview" });
const hover = (element: HTMLElement) => fireEvent.pointerOver(element, { pointerType: "mouse" });

it("previews a candidate without picking it, then inserts, copies and sends the original file token", async () => {
  const user = userEvent.setup();
  const send = vi.fn();
  const { open } = show(<Draft send={send} />);
  const input = screen.getByRole("textbox");
  await user.type(input, "Use @take");
  const option = await screen.findByRole("option", { name: /take 2.mov/ });
  hover(trigger(option));
  expect(screen.queryByRole("dialog")).toBeNull();
  const preview = await card();
  expect(document.activeElement).toBe(input);
  const movie = preview.querySelector("video");
  expect(movie?.getAttribute("preload")).toBe("none");
  expect(movie?.getAttribute("src")).toBe(`${video.stream_url}&version=v2`);
  expect(movie?.autoplay).toBe(false);
  expect(movie?.play).not.toHaveBeenCalled();
  await user.click(within(preview).getByRole("button", { name: "Play" }));
  expect(movie?.play).toHaveBeenCalledOnce();
  expect(screen.getByRole("option")).toBe(option);
  expect(input.textContent).toBe("Use @take");
  fireEvent.change(within(preview).getByRole("slider"), { target: { value: "4.5" } });
  expect(movie?.currentTime).toBe(4.5);
  await user.keyboard("{Escape}");
  expect(screen.queryByRole("dialog")).toBeNull();
  await user.click(option);
  expect(input.textContent).toBe("Use @take 2.mov ");
  const chip = trigger(input);
  expect(chip.closest("[title]")).toBeNull();
  await waitFor(() => expect(chip.querySelector("img")?.src).toBe("blob:poster"));
  hover(chip);
  await card();
  await user.keyboard("{Escape}");
  expect(open).not.toHaveBeenCalled();
  expect(send).not.toHaveBeenCalled();
  const range = document.createRange();
  range.selectNodeContents(input);
  window.getSelection()?.removeAllRanges();
  window.getSelection()?.addRange(range);
  const setData = vi.fn();
  fireEvent.copy(input, { clipboardData: { setData } });
  expect(setData).toHaveBeenCalledWith("text/plain", `Use ${token} `);
  fireEvent.keyDown(input, { key: "Enter" });
  expect(send).toHaveBeenCalledExactlyOnceWith(`Use ${token} `);
});

it("keeps the attachment preview open while crossing to the card and uses touch without navigating", async () => {
  const send = vi.fn();
  const { open } = show(<Draft initial="Keep this" send={send} />);
  const target = trigger(screen.getByRole("list", { name: "Attached files" }));
  hover(target);
  const preview = await card();
  fireEvent.pointerOut(target, { pointerType: "mouse" });
  hover(preview);
  await act(() => new Promise<void>((resolve) => setTimeout(resolve, 270)));
  expect(within(preview).getByRole("img").getAttribute("src")).toBe(
    `${image.stream_url}&version=v2`,
  );
  expect(screen.getByRole("dialog")).toBe(preview);
  fireEvent.pointerOut(preview, { pointerType: "mouse" });
  await waitFor(() => expect(screen.queryByRole("dialog")).toBeNull());
  fireEvent.pointerDown(target, { pointerType: "touch" });
  fireEvent.click(target);
  const touched = await card();
  expect(open).not.toHaveBeenCalled();
  const showModal = vi.fn(),
    showInline = vi.fn();
  Object.assign(touched, { close: vi.fn(), showModal, show: showInline });
  fireEvent.click(within(touched).getByRole("button", { name: "Zoom in" }));
  expect(showModal).toHaveBeenCalledOnce();
  fireEvent.click(within(touched).getByRole("button", { name: "Collapse" }));
  expect(showInline).toHaveBeenCalledOnce();
  fireEvent.pointerDown(target, { pointerType: "touch" });
  fireEvent.click(target);
  expect(open).toHaveBeenCalledExactlyOnceWith(image);
  expect(screen.getByRole("textbox").textContent).toBe("Keep this");
  expect(send).not.toHaveBeenCalled();
});

it("supports saved tags, attachments and reply posters while preserving their normal click actions", async () => {
  const { container, open } = show(
    <>
      <UserMessageBody
        sessionId="s"
        content={messageWithFiles(token, [{ id: "a", file: image }])}
      />
      <FileMedia sessionId="s" reference={video} alt="Video" />
    </>,
  );
  const cover = await screen.findByRole("button", { name: "take 2.mov Expand video" });
  const tag = screen.getByRole("button", { name: "@take 2.mov" });
  const file = screen.getByRole("button", { name: "cover.png" });
  for (const target of [trigger(tag), trigger(file), cover]) {
    hover(target);
    expect((await card()).textContent).toContain(
      target === trigger(file) ? image.name : video.name,
    );
    fireEvent.keyDown(document, { key: "Escape" });
    expect(screen.queryByRole("dialog")).toBeNull();
  }
  expect(open).not.toHaveBeenCalled();
  fireEvent.click(cover);
  expect(container.querySelector("video")).toBeTruthy();
  fireEvent.click(trigger(file));
  expect(open).toHaveBeenCalledWith({ root: image.root, path: image.path });
});

it("falls back without losing the draft if the file is unavailable", async () => {
  vi.mocked(api.fileMeta).mockRejectedValue(new Error("missing"));
  const { open } = show(<Draft initial={token} send={vi.fn()} />);
  const input = screen.getByRole("textbox");
  hover(trigger(input));
  expect(await within(await card()).findByText("File unavailable")).toBeTruthy();
  expect(input.textContent).toBe("@take 2.mov");
  expect(open).not.toHaveBeenCalled();
});

it("shows sent question media as thumbnail buttons with a duration, keeping documents as names", async () => {
  const doc = { ...image, name: "readme.txt", path: "readme.txt", mime: "text/plain" };
  const content = messageWithFiles(
    "test",
    [video, image, doc].map((file) => ({ file, id: file.path })),
  );
  const { open } = show(<UserMessageBody sessionId="s" content={content} />);
  const row = within(screen.getByRole("list", { name: "Message attachments" }));
  const movie = row.getByRole("button", { name: video.name });
  const photo = row.getByRole("button", { name: image.name });
  expect(await within(movie).findByText("0:10")).toBeTruthy();
  await waitFor(() => expect(movie.querySelector("img")?.src).toBe("blob:poster"));
  expect(photo.querySelector("img")?.getAttribute("src")).toBe(
    `${image.stream_url}&version=v2&thumbnail=512`,
  );
  expect(row.getByRole("button", { name: doc.name }).querySelector("img")).toBeNull();
  expect(api.fileMeta).toHaveBeenCalledTimes(2);
  hover(trigger(movie));
  const preview = await card();
  expect(preview.querySelector("video")?.getAttribute("src")).toBe(
    `${video.stream_url}&version=v2`,
  );
  expect(open).not.toHaveBeenCalled();
  fireEvent.click(trigger(movie));
  expect(open).toHaveBeenCalledExactlyOnceWith({ root: video.root, path: video.path });
  expect(screen.queryByRole("dialog")).toBeNull();
});

it("keeps a playable poster when the browser requires a direct playback gesture", async () => {
  vi.mocked(HTMLMediaElement.prototype.play).mockRejectedValueOnce(
    new DOMException("Blocked", "NotAllowedError"),
  );
  show(<Draft initial={token} send={vi.fn()} />);
  hover(trigger(screen.getByRole("textbox")));
  const preview = await card();
  fireEvent.click(await within(preview).findByRole("button", { name: "Play" }));
  await waitFor(() => expect(preview.querySelector("video")?.controls).toBe(true));
  expect(preview.querySelector("video")?.poster).toBe("blob:poster");
  expect(within(preview).queryByText("File unavailable")).toBeNull();
});
