import { fireEvent, render, screen } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { useState } from "react";
import { describe, expect, it, vi } from "vitest";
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

function Draft({ send = vi.fn(), initial = "" }: { send?: () => void; initial?: string }) {
  const [value, onChange] = useState(initial);
  return (
    <>
      <FileMentionInput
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

describe("file mention input", () => {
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
