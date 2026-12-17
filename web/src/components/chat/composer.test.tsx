import { fireEvent, render, screen, waitFor } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { useState, useSyncExternalStore } from "react";
import { describe, expect, it, vi } from "vitest";
import { api } from "@/lib/api";
import { AttachmentUploadError } from "@/lib/message-files";
import { type SessionStream, SessionStreams } from "@/lib/session-streams";
import { Composer } from "./composer";

function clipboard(
  files: File[],
  text = "",
): {
  files: File[];
  items: Pick<DataTransferItem, "kind" | "type" | "getAsFile">[];
  getData: (type: string) => string;
} {
  return {
    files,
    items: files.map((file) => ({ kind: "file", type: file.type, getAsFile: () => file })),
    getData: (type: string) => (type === "text/plain" || type === "text" ? text : ""),
  };
}

function compose(props: Partial<Parameters<typeof Composer>[0]> = {}) {
  const defaults = {
    value: "Keep this draft",
    onChange: vi.fn(),
    running: false,
    sending: false,
    stopping: false,
    onSend: vi.fn().mockResolvedValue(undefined),
    onStop: vi.fn().mockResolvedValue(undefined),
    onUpload: vi.fn().mockResolvedValue(undefined),
    ...props,
  };
  render(<Composer {...defaults} />);
  return defaults;
}

function Draft({ upload }: { upload: (files: File[]) => Promise<void> }) {
  const [value, setValue] = useState("Draft: ");
  return (
    <Composer
      value={value}
      onChange={setValue}
      running={false}
      sending={false}
      stopping={false}
      onSend={vi.fn()}
      onStop={vi.fn()}
      onUpload={upload}
    />
  );
}

function SessionComposer({ stream }: { stream: SessionStream }) {
  const view = useSyncExternalStore(stream.subscribe, stream.getSnapshot);
  return (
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
      onUpload={stream.upload}
    />
  );
}

describe("clipboard images", () => {
  it("uploads a screenshot once without replacing the draft or sending a message", () => {
    const props = compose();
    const image = new File(["pixels"], "image.png", { type: "image/png" });
    const input = screen.getByRole("textbox");
    expect(fireEvent.paste(input, { clipboardData: clipboard([image]) })).toBe(false);
    expect(props.onUpload).toHaveBeenCalledExactlyOnceWith([image]);
    expect(props.onChange).not.toHaveBeenCalled();
    expect(props.onSend).not.toHaveBeenCalled();
    expect(input.textContent).toBe("Keep this draft");
  });

  it("reads image items when the browser's file list is empty and ignores non-image items", () => {
    const props = compose({ running: true });
    const images = [
      new File(["first"], "first.png", { type: "image/png" }),
      new File(["second"], "second.webp", { type: "image/webp" }),
    ];
    const data = clipboard(images);
    data.files = [];
    data.items.push(
      { kind: "string", type: "text/html", getAsFile: () => images[0] },
      { kind: "file", type: "image/png", getAsFile: () => null },
      {
        kind: "file",
        type: "application/pdf",
        getAsFile: () => new File(["document"], "report.pdf", { type: "application/pdf" }),
      },
    );
    fireEvent.paste(screen.getByRole("textbox", { name: "Feedback for current turn" }), {
      clipboardData: data,
    });
    expect(props.onUpload).toHaveBeenCalledExactlyOnceWith(images);
    expect(props.onSend).not.toHaveBeenCalled();
  });

  it("retains native plain-text pasting, including mixed image and text clipboards", async () => {
    const upload = vi.fn().mockResolvedValue(undefined);
    const user = userEvent.setup();
    render(<Draft upload={upload} />);
    const input = screen.getByRole("textbox");
    await user.click(input);
    await user.keyboard("{End}");
    await user.paste("中文 https://example.com");
    expect(input.textContent).toBe("Draft: 中文 https://example.com");
    expect(upload).not.toHaveBeenCalled();
    const image = new File(["pixels"], "image.png", { type: "image/png" });
    await user.paste(clipboard([image], " + image") as unknown as DataTransfer);
    expect(input.textContent).toBe("Draft: 中文 https://example.com + image");
    expect(upload).toHaveBeenCalledExactlyOnceWith([image]);
  });

  it.each([{ disabled: true }, { onUpload: undefined }])(
    "leaves the clipboard alone when attachment uploads are unavailable: %s",
    (props) => {
      const upload = vi.fn();
      compose({ onUpload: upload, ...props });
      const image = new File(["pixels"], "image.png", { type: "image/png" });
      expect(
        fireEvent.paste(screen.getByRole("textbox"), { clipboardData: clipboard([image]) }),
      ).toBe(true);
      expect(upload).not.toHaveBeenCalled();
    },
  );

  it("keeps failed image bytes and retries only the unfinished part of an upload", async () => {
    const first = new File(["first"], "first.png", { type: "image/png" });
    const second = new File(["second"], "second.png", { type: "image/png" });
    const upload = vi
      .fn()
      .mockRejectedValueOnce(new AttachmentUploadError("Network interrupted", [second]))
      .mockResolvedValue(undefined);
    const props = compose({ onUpload: upload });
    fireEvent.paste(screen.getByRole("textbox"), { clipboardData: clipboard([first, second]) });
    expect(await screen.findByRole("alert")).toHaveProperty(
      "textContent",
      expect.stringContaining("Network interrupted"),
    );
    fireEvent.click(screen.getByRole("button", { name: "Retry upload" }));
    await waitFor(() => expect(upload).toHaveBeenLastCalledWith([second]));
    expect(screen.queryByRole("alert")).toBeNull();
    expect(props.onChange).not.toHaveBeenCalled();
  });

  it("retains earlier failed images across later pastes and can discard their retry", async () => {
    const upload = vi.fn().mockRejectedValue(new Error("Attachment limit reached"));
    compose({ onUpload: upload });
    const first = new File(["first"], "first.png", { type: "image/png" });
    const second = new File(["second"], "second.png", { type: "image/png" });
    fireEvent.paste(screen.getByRole("textbox"), { clipboardData: clipboard([first]) });
    await screen.findByRole("alert");
    fireEvent.paste(screen.getByRole("textbox"), { clipboardData: clipboard([second]) });
    await waitFor(() => expect(upload).toHaveBeenCalledTimes(2));
    upload.mockResolvedValueOnce(undefined);
    fireEvent.click(screen.getByRole("button", { name: "Retry upload" }));
    await waitFor(() => expect(upload).toHaveBeenLastCalledWith([first, second]));
    fireEvent.paste(screen.getByRole("textbox"), { clipboardData: clipboard([first]) });
    await screen.findByRole("alert");
    fireEvent.click(screen.getByRole("button", { name: "Discard failed pasted images" }));
    expect(screen.queryByRole("alert")).toBeNull();
  });

  it("uses the existing session upload path and waits for the image before enabling send", async () => {
    const registry = new SessionStreams(vi.fn());
    const stream = registry.get("pasted-image");
    let finish!: (value: Awaited<ReturnType<typeof api.uploadFile>>) => void;
    const upload = vi.spyOn(api, "uploadFile").mockReturnValueOnce(
      new Promise((resolve) => {
        finish = resolve;
      }),
    );
    const view = render(<SessionComposer stream={stream} />);
    const image = new File(["pixels"], "image.png", { type: "image/png" });
    fireEvent.paste(screen.getByRole("textbox"), { clipboardData: clipboard([image]) });
    expect(upload).toHaveBeenCalledExactlyOnceWith("pasted-image", image);
    expect(screen.getByRole("button", { name: "Send message" })).toHaveProperty("disabled", true);
    expect(screen.getByRole("status").textContent).toBe("Uploading attachments…");
    finish({
      root: "workspace",
      path: "uploads/image.png",
      name: "image.png",
      type: "file",
      mime: "image/png",
      size_bytes: image.size,
      modified_at: 1,
    });
    await screen.findByRole("list", { name: "Attached files" });
    expect(screen.getByRole("button", { name: "Send message" })).toHaveProperty("disabled", false);
    expect(stream.getSnapshot().draft).toBe("");
    view.unmount();
    registry.dispose();
  });
});

describe("running composer", () => {
  it("can inspect and remove a full quoted response without replacing the draft", () => {
    const remove = vi.fn(),
      change = vi.fn(),
      send = vi.fn().mockResolvedValue(undefined);
    const quote = { id: "reply", text: "Beginning\n\nMiddle\n\nEnd" };
    render(
      <Composer
        value="Follow-up"
        onChange={change}
        running={false}
        sending={false}
        stopping={false}
        onSend={send}
        onStop={vi.fn()}
        quote={quote}
        onRemoveQuote={remove}
      />,
    );
    fireEvent.click(screen.getByText("Quoting Morph's response"));
    expect(screen.getByRole("blockquote").textContent).toBe(quote.text);
    expect(screen.getByRole("textbox").textContent).toBe("Follow-up");
    fireEvent.click(screen.getByRole("button", { name: "Remove quoted response" }));
    expect(remove).toHaveBeenCalledOnce();
    expect(change).not.toHaveBeenCalled();
  });

  it("accepts feedback while running and gives stopping its own control", () => {
    const send = vi.fn().mockResolvedValue(undefined),
      stop = vi.fn().mockResolvedValue(undefined),
      change = vi.fn();
    render(
      <Composer
        value="Correction"
        onChange={change}
        running
        sending={false}
        stopping={false}
        onSend={send}
        onStop={stop}
      />,
    );
    const input = screen.getByRole("textbox", { name: "Feedback for current turn" });
    expect(input.getAttribute("aria-disabled")).toBe("false");
    input.textContent = "More context";
    fireEvent.input(input);
    expect(change).toHaveBeenCalledWith("More context");
    fireEvent.click(screen.getByRole("button", { name: "Send feedback" }));
    expect(send).toHaveBeenCalledWith("Correction");
    fireEvent.click(screen.getByRole("button", { name: "Stop" }));
    expect(stop).toHaveBeenCalled();
  });
});

describe("composer reference button", () => {
  const resources = ["Opening", "Closing"].map((name) => ({
    id: name,
    resource: { name, kind: "frame" as const, uri: `morph-canvas://session/${name}` },
  }));

  it("opens and dismisses the picker without inserting a stray @ or submitting the draft", async () => {
    const user = userEvent.setup();
    const props = compose({ resources });
    const trigger = screen.getByRole("button", { name: "Mention a resource" });
    const input = screen.getByRole("textbox");
    await user.click(trigger);
    expect(document.activeElement).toBe(input);
    expect(screen.getAllByRole("option")).toHaveLength(2);
    await user.click(trigger);
    expect(screen.queryByRole("listbox")).toBeNull();
    await user.click(trigger);
    await user.keyboard("{Escape}");
    expect(screen.queryByRole("listbox")).toBeNull();
    expect(input.textContent).toBe("Keep this draft");
    expect(props.onChange).not.toHaveBeenCalled();
    expect(props.onSend).not.toHaveBeenCalled();
  });

  it("filters at the caret and inserts a resource without losing the surrounding text", async () => {
    const user = userEvent.setup();
    const props = compose({ value: "Before after", resources });
    const input = screen.getByRole("textbox");
    input.focus();
    window.getSelection()?.collapse(input.firstChild, 7);
    await user.click(screen.getByRole("button", { name: "Mention a resource" }));
    await user.keyboard("Clos");
    expect(screen.getAllByRole("option")).toHaveLength(1);
    await user.keyboard("{Enter}");
    expect(input.textContent).toBe("Before @Closing after");
    expect(props.onChange).toHaveBeenLastCalledWith(
      "Before [@Closing](morph-canvas://session/Closing) after",
    );
    expect(props.onSend).not.toHaveBeenCalled();
    expect(screen.queryByRole("listbox")).toBeNull();
  });

  it("keeps the picker through IME composition and supports an empty draft", async () => {
    const user = userEvent.setup();
    const props = compose({
      value: "",
      resources: [
        {
          id: "intro",
          resource: { name: "开场", kind: "frame", uri: "morph-canvas://session/intro" },
        },
      ],
    });
    const input = screen.getByRole("textbox");
    await user.click(screen.getByRole("button", { name: "Mention a resource" }));
    fireEvent.compositionStart(input);
    input.textContent = "开";
    window.getSelection()?.collapse(input.firstChild, 1);
    fireEvent.input(input);
    fireEvent.keyDown(input, { key: "Enter", isComposing: true });
    fireEvent.compositionEnd(input);
    await user.click(screen.getByRole("option"));
    expect(input.textContent).toBe("@开场 ");
    expect(props.onSend).not.toHaveBeenCalled();
  });
});
