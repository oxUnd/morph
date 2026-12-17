import { fireEvent, render, screen, waitFor } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { useChatAttachments } from "@/hooks/use-chat-attachments";
import { captureImage } from "@/lib/media-selection";
import { AttachmentUploadError } from "@/lib/message-files";
import { AttachmentPicker } from "./attachment-picker";

vi.mock("@/lib/media-selection", async (original) => ({
  ...(await original<typeof import("@/lib/media-selection")>()),
  captureImage: vi.fn(),
}));

beforeEach(() => {
  vi.stubGlobal(
    "ResizeObserver",
    class {
      observe() {}
      unobserve() {}
      disconnect() {}
    },
  );
  vi.spyOn(HTMLCanvasElement.prototype, "getContext").mockReturnValue(null);
  Object.defineProperty(HTMLDialogElement.prototype, "showModal", {
    configurable: true,
    value: () => {},
  });
  vi.stubGlobal(
    "URL",
    class extends URL {
      static createObjectURL = vi.fn(() => "blob:local-preview");
      static revokeObjectURL = vi.fn();
    },
  );
  vi.spyOn(HTMLDialogElement.prototype, "showModal").mockImplementation(function (
    this: HTMLDialogElement,
  ) {
    this.setAttribute("open", "");
  });
  vi.spyOn(HTMLMediaElement.prototype, "pause").mockImplementation(() => {});
  vi.spyOn(URL, "createObjectURL").mockReturnValue("blob:local-preview");
  vi.spyOn(URL, "revokeObjectURL").mockImplementation(() => {});
  vi.mocked(captureImage).mockImplementation(
    async (_source, _crop, name) => new File(["captured pixels"], name, { type: "image/png" }),
  );
});
afterEach(() => {
  vi.restoreAllMocks();
  vi.unstubAllGlobals();
  Reflect.deleteProperty(HTMLDialogElement.prototype, "showModal");
});

function Picker({ upload }: { upload: (files: File[]) => Promise<void> }) {
  const { picker } = useChatAttachments({
    sessionId: "session",
    disabled: false,
    onUpload: upload,
  });
  return <AttachmentPicker disabled={false} {...picker} />;
}

function choose(files: File[], upload = vi.fn().mockResolvedValue(undefined)) {
  render(<Picker upload={upload} />);
  fireEvent.change(screen.getByLabelText("Choose files, images or videos"), { target: { files } });
  return upload;
}

describe("upload selection", () => {
  it("uploads ordinary files directly in one batch without opening the editor", () => {
    const files = [new File(["document"], "report.pdf"), new File(["text"], "notes.txt")];
    const upload = choose(files);
    expect(upload).toHaveBeenCalledExactlyOnceWith(files);
    expect(screen.queryByRole("dialog")).toBeNull();
  });

  it("edits only media in order and attaches all originals left after skipping", async () => {
    const first = new File(["image"], "photo.png");
    const document = new File(["document"], "report.pdf");
    const video = new File(["video"], "clip.mp4", { type: "video/mp4" });
    const last = new File(["other image"], "photo.png");
    const upload = choose([first, document, video, last]);
    expect(upload).toHaveBeenCalledExactlyOnceWith([document]);
    expect(await screen.findByRole("img", { name: "Preview of photo.png" })).toBeTruthy();
    fireEvent.click(screen.getByRole("button", { name: "Skip attachment" }));
    expect(screen.getByRole("dialog", { name: "clip.mp4" })).toBeTruthy();
    fireEvent.click(screen.getByRole("button", { name: "Attach all originals" }));
    expect(upload).toHaveBeenCalledTimes(2);
    expect(upload).toHaveBeenLastCalledWith([video, last]);
    expect(screen.queryByRole("dialog")).toBeNull();
  });

  it("keeps a failed media selection until it uploads, then advances to the next file", async () => {
    const file = new File(["image"], "first.png");
    const next = new File(["image"], "next.png");
    const upload = vi
      .fn()
      .mockRejectedValueOnce(new Error("Try again"))
      .mockResolvedValue(undefined);
    choose([file, next], upload);
    fireEvent.click(screen.getByRole("button", { name: "Attach original" }));
    expect(await screen.findByRole("alert")).toHaveProperty("textContent", "Try again");
    fireEvent.click(screen.getByRole("button", { name: "Attach original" }));
    await screen.findByRole("heading", { name: "next.png" });
    expect(upload).toHaveBeenLastCalledWith([file]);
    expect(screen.queryByRole("button", { name: "Attach all originals" })).toBeNull();
    fireEvent.click(screen.getByRole("button", { name: "Skip attachment" }));
    expect(screen.queryByRole("dialog")).toBeNull();
  });

  it("sends only the image crop and releases local preview URLs", async () => {
    const upload = choose([new File(["original"], "photo.png", { type: "image/png" })]);
    fireEvent.load(await screen.findByRole("img", { name: "Preview of photo.png" }));
    fireEvent.click(screen.getByText("Capture region (%)"));
    fireEvent.change(screen.getByLabelText("Crop x percent"), { target: { value: "25" } });
    fireEvent.change(screen.getByLabelText("Crop width percent"), { target: { value: "50" } });
    fireEvent.click(screen.getByRole("button", { name: "Attach selected region" }));
    await waitFor(() => expect(screen.queryByRole("dialog")).toBeNull());
    expect(captureImage).toHaveBeenCalledWith(
      expect.any(HTMLImageElement),
      { x: 25, y: 0, width: 50, height: 100 },
      "photo-crop.png",
    );
    expect(upload.mock.calls[0][0][0].name).toBe("photo-crop.png");
    expect(URL.revokeObjectURL).toHaveBeenCalledWith("blob:local-preview");
  });

  it("waits for video seeks and uploads only selected frames in capture order", async () => {
    const upload = choose([new File(["video"], "clip.mp4", { type: "video/mp4" })]);
    await screen.findByRole("button", { name: "Extract frame" });
    const video = document.querySelector("video") as HTMLVideoElement;
    Object.defineProperties(video, { duration: { value: 12 }, readyState: { value: 2 } });
    fireEvent.loadedData(video);
    fireEvent.change(screen.getByLabelText("Position (s)"), { target: { value: "2.5" } });
    fireEvent.blur(screen.getByLabelText("Position (s)"));
    await waitFor(() => expect(video.currentTime).toBe(2.5));
    expect(screen.getByRole("button", { name: "Add current frame" })).toHaveProperty(
      "disabled",
      true,
    );
    fireEvent.seeked(video);
    fireEvent.click(screen.getByRole("button", { name: "Add current frame" }));
    await screen.findByAltText("clip-frame-2.500s-1.png");
    fireEvent.change(screen.getByLabelText("Position (s)"), { target: { value: "7" } });
    fireEvent.blur(screen.getByLabelText("Position (s)"));
    await waitFor(() => expect(video.currentTime).toBe(7));
    fireEvent.seeked(video);
    fireEvent.click(screen.getByRole("button", { name: "Add current frame" }));
    await screen.findByAltText("clip-frame-7.000s-2.png");
    expect(upload).not.toHaveBeenCalled();
    fireEvent.click(screen.getByRole("button", { name: "Attach 2 frames" }));
    await waitFor(() => expect(screen.queryByRole("dialog")).toBeNull());
    expect(upload.mock.calls[0][0].map((file: File) => file.name)).toEqual([
      "clip-frame-2.500s-1.png",
      "clip-frame-7.000s-2.png",
    ]);
  });

  it("allows clearing and retyping numeric bounds without clamping the draft mid-edit", async () => {
    const user = userEvent.setup();
    choose([new File([], "image.png", { type: "image/png" })]);
    fireEvent.load(await screen.findByRole("img", { name: "Preview of image.png" }));
    fireEvent.click(screen.getByText("Capture region (%)"));
    for (const [name, value] of [
      ["x", "25"],
      ["y", "25"],
      ["width", "50"],
      ["height", "50"],
    ]) {
      const input = screen.getByLabelText(`Crop ${name} percent`);
      await user.clear(input);
      await user.type(input, value);
      expect(input).toHaveProperty("value", value);
    }
    await user.click(screen.getByRole("button", { name: "Attach selected region" }));
    await waitFor(() => expect(screen.queryByRole("dialog")).toBeNull());
    expect(captureImage).toHaveBeenCalledWith(
      expect.any(HTMLImageElement),
      { x: 25, y: 25, width: 50, height: 50 },
      "image-crop.png",
    );
  });

  it("retains selected frames after a partial upload and retries the remaining frame only", async () => {
    const pending = new File(["frame"], "remaining.png", { type: "image/png" });
    const upload = vi
      .fn()
      .mockRejectedValueOnce(new AttachmentUploadError("Interrupted", [pending]))
      .mockResolvedValue(undefined);
    choose([new File([], "clip.mp4", { type: "video/mp4" })], upload);
    await screen.findByRole("button", { name: "Extract frame" });
    const video = document.querySelector("video") as HTMLVideoElement;
    Object.defineProperties(video, { duration: { value: 5 }, readyState: { value: 2 } });
    fireEvent.loadedData(video);
    fireEvent.click(screen.getByRole("button", { name: "Add current frame" }));
    await screen.findByAltText("clip-frame-0.000s-1.png");
    fireEvent.click(screen.getByRole("button", { name: "Attach 1 frame" }));
    await screen.findByRole("button", { name: "Retry remaining uploads" });
    fireEvent.click(screen.getByRole("button", { name: "Retry remaining uploads" }));
    await waitFor(() => expect(screen.queryByRole("dialog")).toBeNull());
    expect(upload).toHaveBeenLastCalledWith([pending]);
  });

  it("attaches a nonzero video range as a video clip and keeps the range for retry", async () => {
    const source = new File(["video bytes"], "source.webm", { type: "video/webm" });
    const upload = vi
      .fn()
      .mockRejectedValueOnce(new AttachmentUploadError("Try again", [source]))
      .mockResolvedValue(undefined);
    choose([source], upload);
    await screen.findByRole("button", { name: "Extract frame" });
    const video = document.querySelector("video") as HTMLVideoElement;
    Object.defineProperty(video, "duration", { value: 12 });
    fireEvent.loadedData(video);
    expect(screen.queryByRole("button", { name: "Attach selected clip" })).toBeNull();
    fireEvent.click(screen.getByRole("button", { name: "Trim video" }));
    fireEvent.click(screen.getByText("Capture region (%)"));
    fireEvent.keyDown(screen.getByRole("slider", { name: "Clip start" }), {
      key: "ArrowRight",
      shiftKey: true,
    });
    fireEvent.keyDown(screen.getByRole("slider", { name: "Clip start" }), {
      key: "ArrowRight",
      shiftKey: true,
    });
    fireEvent.keyDown(screen.getByRole("slider", { name: "Clip end" }), {
      key: "ArrowLeft",
      shiftKey: true,
    });
    fireEvent.change(screen.getByLabelText("Crop width percent"), { target: { value: "50" } });
    fireEvent.click(screen.getByRole("button", { name: "Attach selected clip" }));
    await screen.findByRole("button", { name: "Retry remaining uploads" });
    expect(upload).toHaveBeenLastCalledWith([source], {
      start: 2,
      end: 11,
      crop: { x: 0, y: 0, width: 50, height: 100 },
    });
    fireEvent.click(screen.getByRole("button", { name: "Retry remaining uploads" }));
    await waitFor(() => expect(screen.queryByRole("dialog")).toBeNull());
    expect(upload).toHaveBeenLastCalledWith([source], {
      start: 2,
      end: 11,
      crop: { x: 0, y: 0, width: 50, height: 100 },
    });
  });
});
