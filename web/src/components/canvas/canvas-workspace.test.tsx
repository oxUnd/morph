import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { act, fireEvent, render, screen, waitFor, within } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { useSyncExternalStore } from "react";
import { afterEach, describe, expect, it, vi } from "vitest";
import { FileActions } from "@/components/files/file-actions";
import { api } from "@/lib/api";
import { emptyCanvas } from "@/lib/canvas";
import type { ManagedFile } from "@/lib/files";
import { SessionStreamContext } from "@/lib/session-stream-context";
import { SessionStreams } from "@/lib/session-streams";
import { CanvasButton, CanvasWorkspace } from "./canvas-workspace";

vi.mock("@/lib/api", () => ({
  api: {
    listCanvas: vi.fn(),
    createCanvas: vi.fn(),
    saveCanvas: vi.fn(),
    fileMeta: vi.fn(),
    fileContent: vi.fn(),
    listFiles: vi.fn(),
    canvasFile: vi.fn(),
  },
  errorMessage: (error: Error) => error.message,
  isApiError: (error: { status?: number }) => typeof error.status === "number",
}));
vi.mock("@/components/files/file-thumbnail", () => ({
  FileThumbnail: () => <span>Thumbnail</span>,
}));
const file: ManagedFile = {
  root: "output",
  path: "reference.png",
  name: "reference.png",
  type: "file",
  mime: "image/png",
  size_bytes: 10,
  modified_at: 1,
};
afterEach(() => {
  vi.restoreAllMocks();
  vi.unstubAllGlobals();
});

function Draft({ stream }: { stream: ReturnType<SessionStreams["get"]> }) {
  const state = useSyncExternalStore(stream.subscribe, stream.getSnapshot);
  return (
    <>
      <CanvasButton />
      <FileActions file={file} />
      <output aria-label="Draft">{state.draft}</output>
      <output aria-label="Attachments">{state.files.length}</output>
    </>
  );
}

function setup(mobile = false, shared = false) {
  const streams = new SessionStreams(vi.fn());
  const stream = streams.get("session");
  stream.setDraft("Existing draft");
  vi.stubGlobal("matchMedia", () => ({ matches: !mobile }));
  const view = render(
    <QueryClientProvider
      client={new QueryClient({ defaultOptions: { queries: { retry: false } } })}
    >
      <SessionStreamContext value={streams}>
        <CanvasWorkspace sessionId="session" shared={shared}>
          <Draft stream={stream} />
        </CanvasWorkspace>
      </SessionStreamContext>
    </QueryClientProvider>,
  );
  return { ...view, stream };
}

describe("creative workspace integration", () => {
  it("opens only on request, adds file actions to the board once and preserves the message draft", async () => {
    vi.mocked(api.listCanvas).mockResolvedValue({ nodes: [] });
    const { stream, unmount } = setup();
    expect(api.listCanvas).not.toHaveBeenCalled();
    fireEvent.click(screen.getByRole("button", { name: "Add reference.png to canvas" }));
    await screen.findByRole("region", { name: "Canvas file: reference.png" });
    fireEvent.click(screen.getByRole("button", { name: "Add reference.png to canvas" }));
    await waitFor(() => expect(stream.canvas.getSnapshot().document.items).toHaveLength(1));
    fireEvent.click(screen.getByRole("button", { name: "Use in message" }));
    expect(stream.getSnapshot().files[0].file.path).toBe(file.path);
    expect(stream.getSnapshot().draft).toBe("Existing draft");
    /* Save before unmount so the test leaves no asynchronous work behind. */
    vi.mocked(api.createCanvas).mockResolvedValue({ id: "board", revision: "revision" });
    await act(() => stream.canvas.flush());
    unmount();
  });

  it("appends selected note context and returns to the conversation on narrow screens", async () => {
    vi.mocked(api.listCanvas).mockResolvedValue({
      nodes: [
        {
          id: "board",
          meta: {
            ...emptyCanvas(),
            items: [
              {
                id: "brief",
                kind: "note",
                text: "Use soft lighting",
                x: 0,
                y: 0,
                width: 280,
                height: 220,
              },
            ],
          },
          updated_at: 1,
        },
      ],
    });
    const { stream } = setup(true);
    fireEvent.click(screen.getByRole("button", { name: "Canvas" }));
    const header = await screen.findByRole("button", { name: "Select note" });
    fireEvent.keyDown(header, { key: "Enter" });
    fireEvent.click(screen.getByRole("button", { name: "Use in message" }));
    expect(stream.getSnapshot().draft).toBe("Existing draft\n\nCanvas notes:\nUse soft lighting");
    expect(screen.getByRole("button", { name: "Canvas" }).getAttribute("aria-expanded")).toBe(
      "false",
    );
    expect(screen.queryByRole("complementary", { name: "Canvas workspace" })).toBeNull();
  });

  it("preserves a typed note across closing the board and guards an unsaved page exit", async () => {
    vi.mocked(api.listCanvas).mockResolvedValue({ nodes: [] });
    const { stream, unmount } = setup();
    fireEvent.click(screen.getByRole("button", { name: "Canvas" }));
    await waitFor(() => expect(stream.canvas.getSnapshot().ready).toBe(true));
    fireEvent.click(screen.getByRole("button", { name: "Add to canvas" }));
    fireEvent.click(screen.getByRole("button", { name: "Add note" }));
    fireEvent.click(screen.getByRole("button", { name: "Edit note" }));
    fireEvent.change(screen.getByRole("textbox", { name: "Edit canvas note" }), {
      target: { value: "Save while typing" },
    });
    const exit = new Event("beforeunload", { cancelable: true });
    window.dispatchEvent(exit);
    expect(exit.defaultPrevented).toBe(true);
    fireEvent.click(screen.getByRole("button", { name: "Close canvas" }));
    fireEvent.click(screen.getByRole("button", { name: "Canvas" }));
    expect(stream.canvas.getSnapshot().document.items[0]).toEqual(
      expect.objectContaining({ text: "Save while typing" }),
    );
    vi.mocked(api.createCanvas).mockResolvedValue({ id: "board", revision: "revision" });
    await act(() => stream.canvas.flush());
    unmount();
  });

  it("retries opening a failed board without writing an empty replacement", async () => {
    vi.mocked(api.listCanvas).mockRejectedValueOnce(new Error("Offline"));
    const { stream } = setup();
    fireEvent.click(screen.getByRole("button", { name: "Canvas" }));
    expect(await screen.findByRole("alert")).toHaveProperty(
      "textContent",
      expect.stringContaining("Offline"),
    );
    expect(stream.canvas.getSnapshot().ready).toBe(false);
    vi.mocked(api.listCanvas).mockResolvedValue({ nodes: [] });
    fireEvent.click(screen.getByRole("button", { name: "Retry opening" }));
    await waitFor(() => expect(stream.canvas.getSnapshot().ready).toBe(true));
    expect(api.saveCanvas).not.toHaveBeenCalled();
  });

  it("configures a workflow, duplicates a frame with its children and reuses a template with fresh IDs", async () => {
    vi.mocked(api.listCanvas).mockResolvedValue({ nodes: [] });
    vi.mocked(api.createCanvas).mockResolvedValue({ id: "board", revision: "revision" });
    vi.mocked(api.saveCanvas).mockResolvedValue({ id: "board", revision: "revision" });
    const { stream, unmount } = setup();
    fireEvent.click(screen.getByRole("button", { name: "Canvas" }));
    await waitFor(() => expect(stream.canvas.getSnapshot().ready).toBe(true));
    fireEvent.click(screen.getByRole("button", { name: "Add to canvas" }));
    fireEvent.click(screen.getByRole("button", { name: "Add text generation node" }));
    fireEvent.change(screen.getByLabelText("Generation node prompt"), {
      target: { value: "Write a warm creative brief" },
    });
    fireEvent.click(screen.getByRole("button", { name: "More selection actions" }));
    fireEvent.click(screen.getByRole("button", { name: "Group canvas selection" }));
    fireEvent.click(screen.getByRole("button", { name: "Duplicate selected canvas items" }));
    const duplicated = stream.canvas.getSnapshot().document.items;
    expect(duplicated).toHaveLength(4);
    expect(duplicated[2].group).toBe(duplicated[3].id);
    expect(duplicated[2].group).not.toBe(duplicated[0].group);
    fireEvent.click(screen.getByRole("button", { name: "Canvas options" }));
    fireEvent.click(screen.getByRole("checkbox", { name: "Snap" }));
    expect(stream.canvas.getSnapshot().document.settings?.snap).toBe(true);
    await userEvent.keyboard("{Escape}");
    fireEvent.keyDown(screen.getAllByRole("button", { name: "Select Untitled frame" })[1], {
      key: "Enter",
    });
    fireEvent.click(screen.getByRole("button", { name: "Add to canvas" }));
    fireEvent.click(screen.getByRole("button", { name: "Templates" }));
    fireEvent.change(screen.getByLabelText("Workflow template name"), {
      target: { value: "Warm brief workflow" },
    });
    fireEvent.click(screen.getByRole("button", { name: "Save selection" }));
    fireEvent.click(screen.getByRole("button", { name: "Warm brief workflow" }));
    const reused = stream.canvas.getSnapshot().document.items;
    expect(reused).toHaveLength(6);
    expect(new Set(reused.map((item) => item.id)).size).toBe(6);
    expect(reused[4].group).toBe(reused[5].id);
    await act(() => stream.canvas.flush());
    unmount();
    localStorage.clear();
  });

  it("shows a shared viewer board without exposing editing or model execution", async () => {
    vi.mocked(api.listCanvas).mockResolvedValue({ role: "viewer", nodes: [] });
    const { stream } = setup();
    fireEvent.click(screen.getByRole("button", { name: "Canvas" }));
    await waitFor(() => expect(stream.canvas.getSnapshot().ready).toBe(true));
    expect(screen.getByRole("button", { name: "Add to canvas" })).toHaveProperty("disabled", true);
    expect(screen.queryByRole("button", { name: "Add text generation node" })).toBeNull();
    expect(screen.queryByRole("complementary", { name: "Canvas properties" })).toBeNull();
    expect(stream.canvas.getSnapshot().document.items).toHaveLength(0);
  });

  it("keeps selection commands out of the empty board and restores focus when the add menu is dismissed", async () => {
    vi.mocked(api.listCanvas).mockResolvedValue({ nodes: [] });
    const { stream } = setup();
    fireEvent.click(screen.getByRole("button", { name: "Canvas" }));
    await waitFor(() => expect(stream.canvas.getSnapshot().ready).toBe(true));
    expect(screen.queryByRole("toolbar", { name: "Selected canvas items" })).toBeNull();
    expect(screen.queryByLabelText("Group canvas selection")).toBeNull();
    expect(screen.queryByRole("checkbox", { name: "Snap" })).toBeNull();
    const add = screen.getByRole("button", { name: "Add to canvas" });
    await userEvent.click(add);
    expect(screen.getByRole("dialog", { name: "Add to canvas" })).toBeTruthy();
    await userEvent.keyboard("{Escape}");
    expect(screen.queryByRole("dialog", { name: "Add to canvas" })).toBeNull();
    expect(document.activeElement).toBe(add);
  });

  it("focuses a new node prompt and preserves it when the properties panel is closed and reopened", async () => {
    vi.mocked(api.listCanvas).mockResolvedValue({ nodes: [] });
    vi.mocked(api.createCanvas).mockResolvedValue({ id: "board", revision: "revision" });
    const { stream, unmount } = setup();
    fireEvent.click(screen.getByRole("button", { name: "Canvas" }));
    await waitFor(() => expect(stream.canvas.getSnapshot().ready).toBe(true));
    await userEvent.click(screen.getByRole("button", { name: "Add to canvas" }));
    await userEvent.click(screen.getByRole("button", { name: "Add image generation node" }));
    const prompt = screen.getByLabelText("Generation node prompt");
    await waitFor(() => expect(document.activeElement).toBe(prompt));
    fireEvent.change(prompt, { target: { value: "A warm studio poster" } });
    fireEvent.click(screen.getByRole("button", { name: "Close properties" }));
    expect(screen.queryByRole("complementary", { name: "Canvas properties" })).toBeNull();
    fireEvent.click(screen.getByRole("button", { name: "Open item properties" }));
    expect(screen.getByLabelText("Generation node prompt")).toHaveProperty(
      "value",
      "A warm studio poster",
    );
    await act(() => stream.canvas.flush());
    unmount();
  });

  it("opens an owner image from the full canvas in the right file manager instead of a fullscreen dialog", async () => {
    vi.mocked(api.listCanvas).mockResolvedValue({
      role: "owner",
      nodes: [
        {
          id: "board",
          revision: "saved",
          updated_at: 1,
          meta: {
            ...emptyCanvas(),
            items: [{ id: "asset", kind: "file", file, x: 0, y: 0, width: 280, height: 240 }],
          },
        },
      ],
    });
    vi.mocked(api.fileMeta).mockResolvedValue(file);
    vi.mocked(api.fileContent).mockResolvedValue(new Blob(["image"], { type: "image/png" }));
    vi.mocked(api.canvasFile).mockResolvedValue(new Blob(["image"], { type: "image/png" }));
    vi.spyOn(URL, "createObjectURL").mockReturnValue("blob:canvas-preview");
    vi.spyOn(URL, "revokeObjectURL").mockImplementation(() => {});
    const { unmount } = setup(false, true);
    fireEvent.click(await screen.findByRole("button", { name: "Preview reference.png" }));
    const manager = await screen.findByRole("complementary", { name: "File manager" });
    expect(await within(manager).findByRole("img", { name: "reference.png" })).toHaveProperty(
      "src",
      "blob:canvas-preview",
    );
    const canvas = screen.getByRole("application", { name: "Creative canvas" });
    expect(canvas.compareDocumentPosition(manager) & Node.DOCUMENT_POSITION_FOLLOWING).toBeTruthy();
    expect(screen.queryByRole("dialog", { name: "Preview reference.png" })).toBeNull();
    expect(api.fileMeta).toHaveBeenCalledWith("session", file);
    fireEvent.click(within(manager).getByRole("button", { name: "Close files" }));
    expect(screen.getByRole("application", { name: "Creative canvas" })).toBeTruthy();
    unmount();
  });

  it("uses the same file manager for shared images without broadening file access and clears a revoked preview", async () => {
    vi.mocked(api.canvasFile).mockClear();
    vi.mocked(api.listCanvas).mockResolvedValue({
      role: "viewer",
      nodes: [
        {
          id: "board",
          revision: "saved",
          updated_at: 1,
          meta: {
            ...emptyCanvas(),
            items: [
              { id: "shared-image", kind: "file", file, x: 0, y: 0, width: 280, height: 240 },
            ],
          },
        },
      ],
    });
    vi.mocked(api.canvasFile).mockResolvedValue(new Blob(["image"], { type: "image/png" }));
    vi.mocked(api.fileMeta).mockClear();
    vi.mocked(api.fileContent).mockClear();
    vi.mocked(api.listFiles).mockClear();
    vi.spyOn(URL, "createObjectURL").mockReturnValue("blob:shared-preview");
    const revoke = vi.spyOn(URL, "revokeObjectURL").mockImplementation(() => {});
    const { stream, unmount } = setup(false, true);
    fireEvent.click(await screen.findByRole("button", { name: "Preview reference.png" }));
    const manager = await screen.findByRole("complementary", { name: "File manager" });
    expect(await within(manager).findByRole("img", { name: "reference.png" })).toBeTruthy();
    const canvas = screen.getByRole("application", { name: "Creative canvas" });
    expect(canvas.compareDocumentPosition(manager) & Node.DOCUMENT_POSITION_FOLLOWING).toBeTruthy();
    expect(screen.queryByRole("dialog")).toBeNull();
    expect(api.fileMeta).not.toHaveBeenCalled();
    expect(api.fileContent).not.toHaveBeenCalled();
    expect(api.listFiles).not.toHaveBeenCalled();
    fireEvent.click(within(manager).getByRole("button", { name: "Back to files" }));
    expect(within(manager).getByRole("heading", { name: "Canvas files" })).toBeTruthy();
    expect(within(manager).queryByRole("button", { name: "Workspace" })).toBeNull();
    fireEvent.click(within(manager).getByRole("button", { name: "reference.png" }));
    expect(await within(manager).findByRole("img", { name: "reference.png" })).toBeTruthy();
    expect(
      vi
        .mocked(api.canvasFile)
        .mock.calls.every(([session, item]) => session === "session" && item === "shared-image"),
    ).toBe(true);
    vi.mocked(api.listCanvas).mockRejectedValue(
      Object.assign(new Error("Forbidden"), { status: 403 }),
    );
    await act(() => stream.canvas.sync());
    expect(within(manager).queryByRole("img")).toBeNull();
    expect(within(manager).getByRole("heading", { name: "Canvas files" })).toBeTruthy();
    expect(revoke).toHaveBeenCalledWith("blob:shared-preview");
    expect(api.listFiles).not.toHaveBeenCalled();
    unmount();
  });
});
