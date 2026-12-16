import { fireEvent, render, screen } from "@testing-library/react";
import { expect, it, vi } from "vitest";
import { CanvasContext } from "@/lib/canvas-context";
import { FileContext } from "@/lib/file-context";
import { fileMention } from "@/lib/file-mentions";
import { messageWithResources, RESOURCE_MODEL_CONTEXT } from "@/lib/input-resources";
import { messageWithFiles } from "@/lib/message-files";
import { historyItems } from "@/lib/transcript";
import { ChatMessage, UserMessageBody } from "./chat-message";

it("shows only the instruction and pinned link for saved Agent turns and compact messages", () => {
  const reveal = vi.fn();
  const direction = "拆分成多个脚本，放到画布；";
  const name = "小蝌蚪找妈妈·少儿科普动画脚本";
  // A saved turn from before the display change, independent of the current writer.
  const content = [
    direction,
    "Work on these existing Canvas inputs in this Chat. Preserve the originals and do not run upstream steps. Use local tools such as FFmpeg for media editing. Do not call generation models unless explicitly requested. Return Markdown links to each new file using morph-file://workspace/ or morph-file://output/ with a relative path.",
    `Canvas references (reference inputs only; change these cards only when explicitly requested):\n${JSON.stringify([{ node_id: "script", kind: "generation", name, version_id: "version:old" }])}`,
    'Canvas text {"node_id":"script","version_id":"version:old"}:\n# 《小蝌蚪找妈妈》\n\n## 教育目标',
  ].join("\n\n");
  const [item] = historyItems([
    { id: 1, role: "user", turn_id: "turn", content, token_count: 0, compressed: 0, created_at: 0 },
  ]);
  if (item?.kind !== "user") throw new Error("Missing user message");
  const canvas = {
    sessionId: "ses_owner",
    visible: false,
    open: vi.fn(),
    close: vi.fn(),
    addFile: vi.fn(),
    reveal,
  };
  for (const body of [
    <ChatMessage key="live" author="user" content={content} />,
    <ChatMessage key="saved" author="user" content={item.text} sessionId="ses_owner" />,
    <UserMessageBody key="compact" compact content={content} sessionId="ses_owner" />,
  ]) {
    const view = render(<CanvasContext value={canvas}>{body}</CanvasContext>);
    expect(screen.getByText(direction)).toBeTruthy();
    expect(view.container.textContent).not.toMatch(
      /Work on these|Canvas text|node_id|教育目标|《小蝌蚪找妈妈》/,
    );
    expect(screen.getByRole("list").children).toHaveLength(1);
    fireEvent.click(screen.getByRole("button", { name: new RegExp(name) }));
    expect(reveal).toHaveBeenCalledWith("morph-canvas://ses_owner/script?version=version%3Aold");
    reveal.mockClear();
    view.unmount();
  }
});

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

it("shows the requested output before upstream prompts and locates its card", () => {
  const reveal = vi.fn();
  const base = {
    node_id: "cover",
    modality: "image" as const,
    target: false,
    again: false,
    prompt: "Make the cover",
    references: [],
    settings: { ratio: "1:1", count: 3 },
  };
  const video = {
    ...base,
    node_id: "motion",
    modality: "video" as const,
    target: true,
    again: true,
    prompt: "Animate the cover",
    settings: { duration: 5 },
  };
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
      <ChatMessage author="user" content="internal text" questions={[base, video]} />
    </CanvasContext>,
  );
  expect(screen.queryByText("internal text")).toBeNull();
  expect(screen.getByText("Animate the cover").closest("details")).toBeNull();
  expect(screen.getByText(/Generate again.*5 s/)).toBeTruthy();
  const links = screen.getAllByRole("button", { name: "Locate on Canvas" });
  expect(links[0]?.closest("details")).toBeNull();
  fireEvent.click(links[0]);
  expect(reveal).toHaveBeenCalledWith("morph-canvas://ses_owner/motion");
  fireEvent.click(screen.getByText("Upstream steps (1)"));
  expect(screen.getByText(/1:1.*Images × 3/).closest("details")?.open).toBe(true);
});

it("expands long canvas prompts and preserves numbered edits", () => {
  const prompt = `${"Surface texture. ".repeat(22)}Finish in silver.`;
  render(
    <ChatMessage
      author="user"
      content={prompt}
      questions={[
        {
          node_id: "edit",
          modality: "image",
          target: true,
          again: false,
          prompt,
          references: [],
          settings: { operation: "inpaint", edits: [{ id: "1", label: "Keep the logo" }] },
        },
      ]}
    />,
  );
  expect(screen.getByText("Keep the logo")).toBeTruthy();
  expect(screen.queryByText(prompt)).toBeNull();
  fireEvent.click(screen.getByRole("button", { name: "Show full prompt" }));
  expect(screen.getByText(prompt)).toBeTruthy();
});

it("keeps the original agent instructions collapsed within the assignment", () => {
  render(
    <ChatMessage
      author="user"
      label="Assignment"
      content="Write one slogan"
      assignmentDetails="Claim the step"
    />,
  );
  expect(screen.getAllByText("Assignment")).toHaveLength(1);
  const details = screen.getByText("Claim the step").closest("details");
  expect(details?.open).toBe(false);
  fireEvent.click(screen.getByText("Original instructions"));
  expect(details?.open).toBe(true);
});
