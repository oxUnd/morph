import { fireEvent, render, screen } from "@testing-library/react";
import { expect, it, vi } from "vitest";
import { CanvasContext } from "@/lib/canvas-context";
import { FileContext } from "@/lib/file-context";
import { fileMention } from "@/lib/file-mentions";
import { messageWithResources, RESOURCE_MODEL_CONTEXT } from "@/lib/input-resources";
import { messageWithFiles } from "@/lib/message-files";
import { ChatMessage } from "./chat-message";

it("restores named Frame attachments and navigates to their source without showing JSON", () => {
  const reveal = vi.fn();
  const resource = {
    uri: "morph-canvas://ses_owner/frame",
    name: "Opening scene",
    kind: "frame" as const,
    count: 3,
  };
  const content = messageWithResources("Compare this", [{ id: "frame", resource }]);
  render(
    <CanvasContext
      value={{
        sessionId: "ses_owner",
        visible: false,
        open: vi.fn(),
        close: vi.fn(),
        addFile: vi.fn(),
        reveal,
      }}
    >
      <ChatMessage
        author="user"
        content={
          content +
          RESOURCE_MODEL_CONTEXT +
          JSON.stringify([{ ...resource, items: [{ text: "Hidden metadata" }] }])
        }
      />
    </CanvasContext>,
  );
  expect(screen.queryByText(/Hidden metadata/)).toBeNull();
  expect(screen.getByRole("list", { name: "Message resource attachments" })).toBeTruthy();
  fireEvent.click(screen.getByRole("button", { name: /Opening scene/ }));
  expect(reveal).toHaveBeenCalledWith(resource.uri);
});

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
