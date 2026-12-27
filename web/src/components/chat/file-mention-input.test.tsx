import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { fireEvent, render, screen } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { useState } from "react";
import { describe, expect, it, vi } from "vitest";
import { api } from "@/lib/api";
import { fileMention } from "@/lib/file-mentions";
import type { ManagedFile } from "@/lib/files";
import { FileMentionInput } from "./file-mention-input";

const first: ManagedFile = {
  root: "workspace",
  path: "uploads/report.pdf",
  name: "report.pdf",
  type: "file",
  mime: "application/pdf",
  size_bytes: 4,
  modified_at: 1,
};
const second: ManagedFile = { ...first, root: "output", path: "report.pdf" };

function Draft({
  send = vi.fn(),
  initial = "",
  sessionId,
}: {
  send?: () => void;
  initial?: string;
  sessionId?: string;
}) {
  const [value, onChange] = useState(initial);
  return (
    <>
      <FileMentionInput
        sessionId={sessionId}
        value={value}
        onChange={onChange}
        files={[
          { id: "first", file: first },
          { id: "second", file: second },
        ]}
        disabled={false}
        running={false}
        focusVersion={0}
        onPaste={() => {}}
        onSubmit={send}
      />
      <output data-testid="draft">{value}</output>
    </>
  );
}

function CanvasDraft({ send }: { send: () => void }) {
  const [value, onChange] = useState("");
  return (
    <>
      <FileMentionInput
        value={value}
        onChange={onChange}
        files={[]}
        resources={[
          {
            id: "frame",
            resource: {
              uri: "morph-canvas://ses_owner/frame",
              kind: "frame",
              name: "Opening scene",
              count: 3,
            },
          },
          {
            id: "board",
            resource: {
              uri: "morph-canvas://ses_owner",
              kind: "canvas",
              name: "Entire canvas",
            },
          },
        ]}
        disabled={false}
        running={false}
        focusVersion={0}
        onPaste={() => {}}
        onSubmit={send}
      />
      <output data-testid="resource-draft">{value}</output>
    </>
  );
}

describe("file mention input", () => {
  it("completes an explicit-only skill in a new chat without sending", async () => {
    const user = userEvent.setup();
    const send = vi.fn();
    const skills = vi.spyOn(api, "skills").mockResolvedValue({
      skills: [
        {
          name: "review",
          description: "Review code",
          enabled: true,
          allow_implicit_invocation: false,
        },
        { name: "release", description: "Publish", enabled: true, allow_implicit_invocation: true },
        {
          name: "remove",
          description: "Disabled",
          enabled: false,
          allow_implicit_invocation: true,
        },
      ],
    });
    render(
      <QueryClientProvider client={new QueryClient()}>
        <Draft send={send} />
      </QueryClientProvider>,
    );
    const editor = screen.getByRole("textbox");
    await user.type(editor, "please $re");
    await screen.findByText("Review code");
    expect(screen.getAllByRole("option")).toHaveLength(2);
    await user.keyboard("{ArrowDown}{Tab}");
    expect(screen.getByTestId("draft").textContent).toBe("please $review ");
    expect(send).not.toHaveBeenCalled();
    await user.keyboard("$rel{Escape}");
    expect(screen.queryByRole("listbox")).toBeNull();
    skills.mockRestore();
  });

  it("keeps drafts first and pages only registered sources until a directory is requested", async () => {
    const user = userEvent.setup();
    const client = new QueryClient();
    const generated = { ...second, name: "generated.pdf", path: "generated.pdf" };
    const older = { ...first, name: "older.pdf", path: "uploads/older.pdf" };
    const copy = { ...first, name: "copy.pdf", path: "copy.pdf" };
    client.setQueryData(["session-files", "chat"], { items: [copy], next: null });
    const history = vi.spyOn(api, "listFileMessages");
    const mentions = vi
      .spyOn(api, "listMentionFiles")
      .mockResolvedValueOnce({
        items: [first, generated],
        uploads: 1,
        artifacts: 1,
        has_more: true,
      })
      .mockResolvedValue({ items: [older], uploads: 2, artifacts: 1, has_more: false });
    const directory = vi.spyOn(api, "listFiles").mockResolvedValue({
      ...first,
      type: "directory",
      items: [copy],
      offset: 0,
      limit: 50,
      has_more: false,
    });
    render(
      <QueryClientProvider client={client}>
        <Draft sessionId="chat" />
      </QueryClientProvider>,
    );
    await user.type(screen.getByRole("textbox"), "@");
    await screen.findByText("generated.pdf");
    const options = screen.getAllByRole("option");
    expect(options).toHaveLength(3);
    expect(options[0]?.textContent).toContain("Attached");
    expect(options[1]?.textContent).toContain("Attached");
    expect(mentions).toHaveBeenCalledWith("chat", undefined, expect.any(AbortSignal));
    expect(screen.queryByText("copy.pdf")).toBeNull();
    const more = screen.getByRole("button", { name: "Load earlier files" });
    more.focus();
    await user.click(more);
    expect(document.activeElement).toBe(screen.getByRole("textbox"));
    await screen.findByText("older.pdf");
    expect(mentions).toHaveBeenLastCalledWith(
      "chat",
      { uploads: 1, artifacts: 1 },
      expect.any(AbortSignal),
    );
    expect(directory).not.toHaveBeenCalled();
    await user.keyboard("files://workspace/");
    await screen.findByText("copy.pdf");
    expect(directory).toHaveBeenCalledWith(
      "chat",
      { root: "workspace", path: "" },
      0,
      expect.any(AbortSignal),
    );
    expect(history).not.toHaveBeenCalled();
    await user.click(document.body);
    expect(screen.queryByRole("listbox")).toBeNull();
  });

  it("selects named frames and whole canvases through the same at-mention picker", async () => {
    const user = userEvent.setup();
    const send = vi.fn();
    render(<CanvasDraft send={send} />);
    await user.click(screen.getByRole("textbox"));
    await user.type(screen.getByRole("textbox"), "@morph-canvas://");
    expect(screen.getAllByRole("option")).toHaveLength(2);
    await user.keyboard("{Enter}");
    expect(screen.getByRole("textbox").textContent).toBe("@Opening scene ");
    expect(screen.getByTestId("resource-draft").textContent).toContain(
      "morph-canvas://ses_owner/frame",
    );
    expect(send).not.toHaveBeenCalled();
  });
  it("filters attachments, selects with the keyboard, and keeps exact file identity in a visible tag", async () => {
    const user = userEvent.setup();
    const send = vi.fn();
    render(<Draft send={send} />);
    const input = screen.getByRole("textbox");
    await user.click(input);
    await user.type(input, "Use @report");
    expect(screen.getAllByRole("option")).toHaveLength(2);
    await user.keyboard("{ArrowDown}{Enter}");
    expect(send).not.toHaveBeenCalled();
    expect(input.textContent).toBe("Use @report.pdf ");
    expect(screen.getByTestId("draft").textContent).toBe(
      `Use ${fileMention(second.name, second)} `,
    );
    expect(input.querySelector('[contenteditable="false"]')).not.toBeNull();
    await user.type(input, "as the source");
    await user.keyboard("{Enter}");
    expect(send).toHaveBeenCalledOnce();
  });

  it("supports mouse selection, Escape, Shift+Enter, email text and IME without accidental sends", async () => {
    const user = userEvent.setup();
    const send = vi.fn();
    render(<Draft send={send} />);
    const input = screen.getByRole("textbox");
    await user.click(input);
    await user.type(input, "person@example.com ");
    expect(screen.queryByRole("listbox")).toBeNull();
    await user.type(input, "@");
    await user.keyboard("{Escape}");
    expect(screen.queryByRole("listbox")).toBeNull();
    fireEvent.compositionStart(input);
    fireEvent.keyDown(input, { key: "Enter", isComposing: true });
    expect(send).not.toHaveBeenCalled();
    fireEvent.compositionEnd(input);
    await user.click(screen.getAllByRole("option")[0] as HTMLElement);
    await user.keyboard("{Shift>}{Enter}{/Shift}next");
    expect(input.textContent).toContain("\nnext");
    expect(send).not.toHaveBeenCalled();
  });

  it("restores file tags after an external draft change and keeps ordinary pasted HTML as plain text", async () => {
    const user = userEvent.setup();
    const stored = `Read ${fileMention(first.name, first)} now`;
    render(<Draft initial={stored} />);
    const input = screen.getByRole("textbox");
    expect(input.textContent).toBe("Read @report.pdf now");
    await user.click(input);
    await user.paste(" <script>hello</script>");
    expect(input.querySelector("script")).toBeNull();
    expect(screen.getByTestId("draft").textContent).toContain(stored);
  });
});
