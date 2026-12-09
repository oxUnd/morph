import { fireEvent, render, screen } from "@testing-library/react";
import { expect, it, vi } from "vitest";
import { FileContext } from "@/lib/file-context";
import { fileMention } from "@/lib/file-mentions";
import { messageWithFiles } from "@/lib/message-files";
import { ChatMessage } from "./chat-message";

it("restores inline file tags with exact preview targets and lists only this message's attachments", () => {
  const earlier = { root: "output" as const, path: "earlier/report.pdf" };
  const upload = {
    root: "workspace" as const,
    path: "uploads/report.pdf",
    name: "report.pdf",
    type: "file" as const,
    mime: "application/pdf",
    size_bytes: 1,
    modified_at: 1,
  };
  const text = messageWithFiles(
    `Compare ${fileMention(upload.name, upload)} with ${fileMention("report.pdf", earlier)} and ${fileMention("report.pdf", earlier)}`,
    [{ id: "new", file: upload }],
  );
  const open = vi.fn();
  const view = render(
    <FileContext value={{ sessionId: "session", visible: false, open, close: vi.fn() }}>
      <ChatMessage author="user" content={text} />
    </FileContext>,
  );
  const tags = screen.getAllByRole("button", { name: "@report.pdf" });
  expect(tags).toHaveLength(3);
  fireEvent.click(tags[1] as HTMLElement);
  expect(open).toHaveBeenCalledWith(earlier);
  expect(screen.getByRole("list", { name: "Message attachments" }).children).toHaveLength(1);
  view.rerender(
    <FileContext value={{ sessionId: "session", visible: false, open, close: vi.fn() }}>
      <ChatMessage author="user" content={`Use ${fileMention("report.pdf", earlier)}`} />
    </FileContext>,
  );
  expect(screen.queryByRole("list", { name: "Message attachments" })).toBeNull();
  expect(screen.getByRole("button", { name: "@report.pdf" })).toBeTruthy();
});
