import { act, fireEvent, render, screen, waitFor } from "@testing-library/react";
import { useSyncExternalStore } from "react";
import { describe, expect, it, vi } from "vitest";
import { Composer } from "@/components/chat/composer";
import { api } from "@/lib/api";
import { type SessionStream, SessionStreams } from "@/lib/session-streams";
import { useChatAttachments } from "./use-chat-attachments";

function transfer(files: File[] = []) {
  return {
    types: ["Files"],
    files,
    items: files.map((file) => ({ kind: "file", getAsFile: () => file })),
    dropEffect: "none",
  };
}

function Area({
  sessionId = "session",
  disabled = false,
  onUpload,
  children,
}: {
  sessionId?: string;
  disabled?: boolean;
  onUpload: (files: File[]) => Promise<void>;
  children?: React.ReactNode;
}) {
  const drop = useChatAttachments({ sessionId, disabled, onUpload });
  return (
    <section aria-label="Drop area" {...drop.handlers}>
      <p>Transcript</p>
      {drop.picker.editor && (
        <button type="button" onClick={drop.picker.editor.onClose}>
          Editing {drop.picker.editor.file.name}
        </button>
      )}
      {drop.dragging && <div role="status">Drop files</div>}
      {drop.failure && (
        <div role="alert">
          {drop.failure.message}
          {drop.failure.files.length > 0 && (
            <button type="button" onClick={drop.retry}>
              Retry upload
            </button>
          )}
          <button type="button" onClick={drop.discard}>
            Discard
          </button>
        </div>
      )}
      <dialog open aria-label="File preview">
        Preview
      </dialog>
      {children}
    </section>
  );
}

function SessionArea({ stream }: { stream: SessionStream }) {
  const view = useSyncExternalStore(stream.subscribe, stream.getSnapshot);
  return (
    <Area sessionId={stream.id} onUpload={stream.upload}>
      <Composer
        value={view.draft}
        onChange={stream.setDraft}
        files={view.files}
        uploading={view.uploading > 0}
        running={false}
        sending={false}
        stopping={false}
        onSend={stream.sendPrompt}
        onStop={vi.fn()}
      />
    </Area>
  );
}

describe("conversation file drops", () => {
  it("highlights protected file drags across nested elements and resets on cancellation", () => {
    render(<Area onUpload={vi.fn()} />);
    const area = screen.getByRole("region", { name: "Drop area" });
    const child = screen.getByText("Transcript");
    const dataTransfer = transfer();
    expect(fireEvent.dragEnter(area, { dataTransfer })).toBe(false);
    fireEvent.dragEnter(child, { dataTransfer });
    fireEvent.dragLeave(area, { dataTransfer });
    expect(screen.getByRole("status").textContent).toBe("Drop files");
    fireEvent.dragOver(child, { dataTransfer });
    expect(dataTransfer.dropEffect).toBe("copy");
    fireEvent.dragLeave(child, { dataTransfer });
    expect(screen.queryByRole("status")).toBeNull();
    for (const cancel of [
      () => fireEvent.keyDown(window, { key: "Escape" }),
      () => fireEvent.blur(window),
      () => fireEvent.dragEnd(window),
    ]) {
      fireEvent.dragEnter(child, { dataTransfer });
      expect(screen.getByRole("status")).toBeTruthy();
      cancel();
      expect(screen.queryByRole("status")).toBeNull();
    }
  });

  it("reads fallback file items and splits media previews from direct uploads", () => {
    const onUpload = vi.fn().mockResolvedValue(undefined);
    render(<Area onUpload={onUpload} />);
    const files = [
      new File(["pixels"], "photo.png", { type: "image/png" }),
      new File(["document"], "report.pdf", { type: "application/pdf" }),
    ];
    const dataTransfer = transfer(files);
    dataTransfer.files = [];
    fireEvent.dragEnter(screen.getByText("Transcript"), { dataTransfer });
    expect(fireEvent.drop(screen.getByText("Transcript"), { dataTransfer })).toBe(false);
    expect(onUpload).toHaveBeenCalledExactlyOnceWith([files[1]]);
    expect(screen.getByText("Editing photo.png")).toBeTruthy();
    expect(screen.queryByRole("status")).toBeNull();
  });

  it("keeps the current preview when another drop appends media", () => {
    const onUpload = vi.fn();
    render(<Area onUpload={onUpload} />);
    const target = screen.getByText("Transcript");
    fireEvent.drop(target, { dataTransfer: transfer([new File(["one"], "first.mov")]) });
    const current = screen.getByRole("button", { name: "Editing first.mov" });
    fireEvent.drop(target, { dataTransfer: transfer([new File(["two"], "next.webp")]) });
    expect(screen.getByRole("button", { name: "Editing first.mov" })).toBe(current);
    fireEvent.click(current);
    expect(screen.getByRole("button", { name: "Editing next.webp" })).toBeTruthy();
    expect(onUpload).not.toHaveBeenCalled();
  });

  it("leaves text and URL drags alone and prevents file navigation outside the conversation", () => {
    const onUpload = vi.fn();
    render(<Area onUpload={onUpload} />);
    const area = screen.getByRole("region", { name: "Drop area" });
    const text = { types: ["text/plain", "text/uri-list"], files: [], items: [] };
    expect(fireEvent.dragEnter(area, { dataTransfer: text })).toBe(true);
    expect(fireEvent.dragOver(area, { dataTransfer: text })).toBe(true);
    expect(fireEvent.drop(area, { dataTransfer: text })).toBe(true);
    expect(fireEvent.drop(window, { dataTransfer: text })).toBe(true);
    const dataTransfer = transfer([new File(["x"], "a.txt")]);
    expect(fireEvent.dragOver(window, { dataTransfer })).toBe(false);
    expect(dataTransfer.dropEffect).toBe("none");
    expect(fireEvent.drop(window, { dataTransfer })).toBe(false);
    expect(onUpload).not.toHaveBeenCalled();
  });

  it("ignores files dropped in dialogs or while attachments are unavailable", () => {
    const onUpload = vi.fn();
    const view = render(<Area onUpload={onUpload} />);
    const area = screen.getByRole("region", { name: "Drop area" });
    const dataTransfer = transfer([new File(["x"], "a.txt")]);
    fireEvent.dragEnter(screen.getByRole("dialog"), { dataTransfer });
    fireEvent.drop(screen.getByRole("dialog"), { dataTransfer });
    expect(screen.queryByRole("status")).toBeNull();
    fireEvent.dragEnter(area, { dataTransfer });
    expect(screen.getByRole("status")).toBeTruthy();
    view.rerender(<Area disabled onUpload={onUpload} />);
    expect(screen.queryByRole("status")).toBeNull();
    expect(fireEvent.drop(area, { dataTransfer })).toBe(false);
    expect(onUpload).not.toHaveBeenCalled();
  });

  it("rejects folders without uploading a partial selection, but accepts empty regular files", () => {
    const onUpload = vi.fn().mockResolvedValue(undefined);
    render(<Area onUpload={onUpload} />);
    const area = screen.getByRole("region", { name: "Drop area" });
    const file = new File([], "empty.txt");
    fireEvent.drop(area, {
      dataTransfer: {
        ...transfer([file]),
        items: [
          { kind: "file", webkitGetAsEntry: () => ({ isDirectory: true }) },
          { kind: "file", getAsFile: () => file },
        ],
      },
    });
    expect(screen.getByRole("alert").textContent).toContain("Folders cannot be attached");
    expect(onUpload).not.toHaveBeenCalled();
    expect(screen.queryByRole("button", { name: "Retry upload" })).toBeNull();
    fireEvent.click(screen.getByRole("button", { name: "Discard" }));
    fireEvent.drop(area, { dataTransfer: transfer([file]) });
    expect(onUpload).toHaveBeenCalledExactlyOnceWith([file]);
    fireEvent.drop(area, { dataTransfer: transfer() });
    expect(screen.getByRole("alert").textContent).toContain("No readable files were found");
  });

  it("retains failed batches for retry and can discard them", async () => {
    const onUpload = vi.fn().mockRejectedValue(new Error("Storage quota exceeded"));
    render(<Area onUpload={onUpload} />);
    const area = screen.getByRole("region", { name: "Drop area" });
    const first = new File(["first"], "first.txt");
    const second = new File(["second"], "second.txt");
    fireEvent.drop(area, { dataTransfer: transfer([first]) });
    await screen.findByRole("alert");
    fireEvent.drop(area, { dataTransfer: transfer([second]) });
    await act(async () => {});
    onUpload.mockResolvedValueOnce(undefined);
    fireEvent.click(screen.getByRole("button", { name: "Retry upload" }));
    expect(onUpload).toHaveBeenLastCalledWith([first, second]);
    expect(screen.queryByRole("alert")).toBeNull();
    fireEvent.drop(area, { dataTransfer: transfer([first]) });
    await screen.findByRole("alert");
    fireEvent.click(screen.getByRole("button", { name: "Discard" }));
    expect(screen.queryByRole("alert")).toBeNull();
  });

  it("ignores a late failure after changing sessions and clears unuploaded retries", async () => {
    let reject!: (error: Error) => void;
    const oldUpload = vi.fn().mockReturnValue(
      new Promise((_resolve, fail) => {
        reject = fail;
      }),
    );
    const nextUpload = vi.fn().mockRejectedValue(new Error("Next session failed"));
    const view = render(<Area sessionId="old" onUpload={oldUpload} />);
    const file = new File(["x"], "a.txt");
    const video = new File(["video"], "clip.mp4");
    fireEvent.drop(screen.getByRole("region"), { dataTransfer: transfer([file, video]) });
    expect(screen.getByText("Editing clip.mp4")).toBeTruthy();
    view.rerender(<Area sessionId="next" onUpload={nextUpload} />);
    expect(screen.queryByText("Editing clip.mp4")).toBeNull();
    await act(async () => reject(new Error("Old session failed")));
    expect(screen.queryByRole("alert")).toBeNull();
    fireEvent.drop(screen.getByRole("region"), { dataTransfer: transfer([file]) });
    await screen.findByRole("alert");
    view.rerender(<Area sessionId="old" onUpload={oldUpload} />);
    expect(screen.queryByRole("alert")).toBeNull();
  });

  it("attaches uploads through the session store, preserves the draft and retries only unfinished files", async () => {
    const registry = new SessionStreams(vi.fn());
    const stream = registry.get("dropped-files");
    stream.setDraft("Keep this draft");
    const first = new File(["first"], "first.txt");
    const second = new File(["second"], "second.txt");
    const uploaded = (file: File) => ({
      root: "workspace" as const,
      path: `uploads/${file.name}`,
      name: file.name,
      type: "file" as const,
      mime: "text/plain",
      size_bytes: file.size,
      modified_at: 1,
    });
    let finish!: (value: ReturnType<typeof uploaded>) => void;
    const upload = vi
      .spyOn(api, "uploadFile")
      .mockReturnValueOnce(
        new Promise((resolve) => {
          finish = resolve;
        }),
      )
      .mockRejectedValueOnce(new Error("Connection lost"))
      .mockResolvedValueOnce(uploaded(second));
    const send = vi.spyOn(api, "sendTurn");
    const view = render(<SessionArea stream={stream} />);
    fireEvent.drop(screen.getByText("Transcript"), { dataTransfer: transfer([first, second]) });
    expect(screen.getByRole("button", { name: "Send message" })).toHaveProperty("disabled", true);
    expect(stream.getSnapshot().uploading).toBe(2);
    finish(uploaded(first));
    await screen.findByRole("alert");
    expect(stream.getSnapshot().files.map((item) => item.file.name)).toEqual([first.name]);
    fireEvent.click(screen.getByRole("button", { name: "Retry upload" }));
    await waitFor(() => expect(stream.getSnapshot().files).toHaveLength(2));
    expect(upload.mock.calls.map(([session, file]) => [session, file.name])).toEqual([
      ["dropped-files", first.name],
      ["dropped-files", second.name],
      ["dropped-files", second.name],
    ]);
    expect(screen.getByRole("textbox").textContent).toBe("Keep this draft");
    expect(stream.getSnapshot().draft).toBe("Keep this draft");
    expect(send).not.toHaveBeenCalled();
    expect(screen.getByRole("button", { name: "Send message" })).toHaveProperty("disabled", false);
    view.unmount();
    registry.dispose();
  });
});
