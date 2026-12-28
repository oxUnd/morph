import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { act, fireEvent, render, screen, waitFor, within } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { useSyncExternalStore } from "react";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { FileActions } from "@/components/files/file-actions";
import { FilesButton } from "@/components/files/file-manager-provider";
import { api } from "@/lib/api";
import { type CanvasDocument, type CanvasItem, emptyCanvas } from "@/lib/canvas";
import type { CanvasGeneration } from "@/lib/canvas-creative";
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
    listFileMessages: vi.fn(),
    uploadFile: vi.fn(),
    canvasFile: vi.fn(),
    listArtifacts: vi.fn(),
    runCanvas: vi.fn(),
    canvasRuns: vi.fn(),
    canvasModels: vi.fn(),
    sendTurn: vi.fn(),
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
beforeEach(() => {
  localStorage.removeItem("morph.canvas.view.session");
});
afterEach(() => {
  localStorage.removeItem("morph.panel-width.chat");
  localStorage.removeItem("morph.panel-open.canvas.session");
  localStorage.removeItem("morph.panel-open.files.session");
  vi.restoreAllMocks();
  vi.unstubAllGlobals();
});

function Draft({ stream }: { stream: ReturnType<SessionStreams["get"]> }) {
  const state = useSyncExternalStore(stream.subscribe, stream.getSnapshot);
  return (
    <>
      <CanvasButton hasContent={state.state.canvasHasContent} />
      <FilesButton />
      <FileActions file={file} />
      <output aria-label="Draft">{state.draft}</output>
      <output aria-label="Attachments">{state.files.length}</output>
    </>
  );
}

function setup(mobile = false, shared = false, sessionId = "session") {
  const streams = new SessionStreams(vi.fn());
  const stream = streams.get(sessionId);
  stream.setDraft("Existing draft");
  vi.stubGlobal("matchMedia", () => ({ matches: !mobile }));
  const view = render(
    <QueryClientProvider
      client={new QueryClient({ defaultOptions: { queries: { retry: false } } })}
    >
      <SessionStreamContext value={streams}>
        <CanvasWorkspace sessionId={sessionId} shared={shared}>
          <Draft stream={stream} />
        </CanvasWorkspace>
      </SessionStreamContext>
    </QueryClientProvider>,
  );
  return { ...view, stream };
}

function mockCanvasSize() {
  vi.spyOn(Element.prototype, "getBoundingClientRect").mockReturnValue({
    x: 0,
    y: 0,
    left: 0,
    top: 0,
    right: 900,
    bottom: 700,
    width: 900,
    height: 700,
    toJSON() {},
  });
}

describe("creative workspace integration", () => {
  it("shows saved content from the session stream without loading a closed board", () => {
    vi.mocked(api.listCanvas).mockClear();
    const { stream } = setup();
    const button = screen.getByRole("button", { name: "Canvas" });
    const push = (id: number, event: string, data: object) =>
      act(() => stream.receive({ id, event, data: JSON.stringify(data) }));
    const filled = () => button.querySelector("svg.text-success path[fill='currentColor']");
    expect(button.title).toBe("");
    expect(filled()).toBeNull();
    push(1, "snapshot", { status: "idle", canvas_has_content: true });
    expect(button.title).toBe("Canvas has content");
    expect(filled()).not.toBeNull();
    push(2, "canvas.updated", {});
    expect(filled()).not.toBeNull();
    push(3, "canvas.updated", { canvas_has_content: false });
    expect(button.title).toBe("Canvas is empty");
    expect(filled()).toBeNull();
    push(4, "canvas.updated", { canvas_has_content: true });
    expect(filled()).not.toBeNull();
    push(5, "snapshot", { status: "idle", canvas_has_content: false });
    expect(filled()).toBeNull();
    expect(button.getAttribute("aria-expanded")).toBe("false");
    expect(api.listCanvas).not.toHaveBeenCalled();
  });

  async function chooseCreationTool(label: string) {
    fireEvent.click(screen.getByRole("button", { name: "Generation settings" }));
    const menu = await screen.findByRole("dialog", { name: "Generation settings" });
    fireEvent.click(within(menu).getByRole("button", { name: label }));
  }
  it("restores both panels independently on reload and leaves a closed canvas unloaded", async () => {
    vi.mocked(api.listCanvas).mockResolvedValue({ nodes: [] });
    vi.mocked(api.listArtifacts).mockResolvedValue({
      items: [],
      offset: 0,
      limit: 50,
      has_more: false,
    });
    vi.mocked(api.listFileMessages).mockResolvedValue({ items: [], limit: 50, has_more: false });
    const click = (name: string) => fireEvent.click(screen.getByRole("button", { name }));
    const first = setup();
    click("Canvas");
    click("Files");
    await waitFor(() => expect(first.stream.canvas.getSnapshot().ready).toBe(true));
    first.unmount();

    const other = setup(false, false, "other");
    expect(screen.queryByRole("button", { name: "Close canvas" })).toBeNull();
    expect(screen.queryByRole("button", { name: "Close files" })).toBeNull();
    other.unmount();

    const restored = setup();
    await waitFor(() => expect(restored.stream.canvas.getSnapshot().ready).toBe(true));
    expect(screen.getByRole("button", { name: "Close files" })).toBeTruthy();
    click("Close canvas");
    restored.unmount();

    vi.mocked(api.listCanvas).mockClear();
    const filesOnly = setup();
    expect(screen.queryByRole("button", { name: "Close canvas" })).toBeNull();
    click("Files");
    filesOnly.unmount();
    setup();
    expect(screen.queryByRole("button", { name: "Close files" })).toBeNull();
    expect(api.listCanvas).not.toHaveBeenCalled();
  });

  it("sends a creative brief directly to the owning Chat without changing its draft or creating a step", async () => {
    vi.mocked(api.listCanvas).mockResolvedValue({ nodes: [] });
    vi.mocked(api.sendTurn)
      .mockReset()
      .mockRejectedValueOnce(new Error("Offline"))
      .mockResolvedValueOnce({ turn_id: "creative-turn", status: "accepted" });
    const { stream, unmount } = setup();
    const run = vi.spyOn(stream.canvasWorkflow, "run");
    fireEvent.click(screen.getByRole("button", { name: "Canvas" }));
    const form = within(await screen.findByRole("form", { name: "Create with Morph" }));
    expect(form.queryByRole("combobox")).toBeNull();
    expect(form.queryByRole("button", { name: "Creative settings" })).toBeNull();
    const input = form.getByLabelText<HTMLTextAreaElement>("Creative direction");
    expect(input.rows).toBe(1);
    expect(form.getByRole("button", { name: "Add references" }).title).toBe("Add references");
    expect(form.getByRole<HTMLButtonElement>("button", { name: "Send" }).disabled).toBe(true);
    fireEvent.change(input, { target: { value: "Make three covers" } });
    fireEvent.keyDown(input, { key: "Enter", isComposing: true });
    fireEvent.keyDown(input, { key: "Enter", shiftKey: true });
    expect(api.sendTurn).not.toHaveBeenCalled();
    fireEvent.keyDown(input, { key: "Enter" });
    await form.findByText("Offline");
    expect(input.value).toBe("Make three covers");
    fireEvent.click(form.getByRole("button", { name: "Send" }));
    await waitFor(() => expect(stream.getSnapshot().state.turnId).toBe("creative-turn"));
    expect(api.sendTurn).toHaveBeenLastCalledWith(
      "session",
      "Make three covers",
      [],
      "Make three covers",
      [],
      true,
    );
    expect(stream.getSnapshot().draft).toBe("Existing draft");
    expect(stream.canvas.getSnapshot().document.items).toHaveLength(0);
    expect(run).not.toHaveBeenCalled();
    expect(screen.queryByRole("form", { name: "Create with Morph" })).toBeNull();
    await expect(stream.submitCanvasIntent("busy", [])).rejects.toThrow(/already running/i);
    expect(api.sendTurn).toHaveBeenCalledTimes(2);
    unmount();
  });

  it("keeps the brief when switching between explicit tools and Chat", async () => {
    vi.mocked(api.listCanvas).mockResolvedValue({ nodes: [] });
    const { unmount } = setup();
    fireEvent.click(screen.getByRole("button", { name: "Canvas" }));
    fireEvent.change(await screen.findByLabelText("Creative direction"), {
      target: { value: "My idea" },
    });
    for (const type of ["image", "video", "audio", "text"]) {
      if (type === "image") await chooseCreationTool("Generate image");
      else {
        fireEvent.click(screen.getByRole("combobox", { name: "Creation output type" }));
        fireEvent.click(await screen.findByRole("option", { name: new RegExp(type, "i") }));
      }
      expect(await screen.findByRole("heading", { name: `Create ${type}` })).toBeTruthy();
    }
    fireEvent.click(screen.getByRole("button", { name: "Start a creation" }));
    expect(screen.getByLabelText<HTMLTextAreaElement>("Creative direction").value).toBe("My idea");
    expect(screen.queryByRole("combobox", { name: "Creation output type" })).toBeNull();
    unmount();
  });

  async function starter() {
    vi.mocked(api.listCanvas).mockResolvedValue({ nodes: [] });
    vi.mocked(api.createCanvas).mockResolvedValue({ id: "board", revision: "initial" });
    vi.mocked(api.saveCanvas).mockResolvedValue({ id: "board", revision: "saved" });
    vi.mocked(api.uploadFile)
      .mockReset()
      .mockImplementation(async (_, input) => ({
        ...file,
        name: input.name,
        path: input.name,
        mime: input.type,
      }));
    const view = setup();
    const run = vi.spyOn(view.stream.canvasWorkflow, "run").mockResolvedValue();
    fireEvent.click(screen.getByRole("button", { name: "Canvas" }));
    await screen.findByRole("form", { name: "Create with Morph" });
    await chooseCreationTool("Generate image");
    const form = screen.getByRole("form", { name: "Create with Morph" });
    const controls = within(form);
    const prompt = controls.getByLabelText<HTMLTextAreaElement>("Creative direction");
    const generate = controls.getByRole<HTMLButtonElement>("button", { name: "Generate" });
    return { ...view, form, controls, prompt, generate, run };
  }

  it("drops managed files at the transformed canvas position in one undo step without uploading", async () => {
    mockCanvasSize();
    vi.spyOn(HTMLElement.prototype, "offsetHeight", "get").mockReturnValue(480);
    vi.spyOn(HTMLElement.prototype, "offsetWidth", "get").mockReturnValue(420);
    vi.spyOn(HTMLElement.prototype, "clientWidth", "get").mockReturnValue(420);
    vi.spyOn(HTMLElement.prototype, "clientHeight", "get").mockReturnValue(480);
    vi.stubGlobal("PointerEvent", MouseEvent);
    const second = { ...file, path: "second.png", name: "second.png" };
    vi.mocked(api.listFiles).mockResolvedValue({
      ...file,
      type: "directory",
      path: "",
      name: "",
      items: [file, second],
      limit: 200,
      offset: 0,
      has_more: false,
    });
    vi.mocked(api.listArtifacts).mockResolvedValue({
      items: [],
      offset: 0,
      limit: 50,
      has_more: false,
    });
    vi.mocked(api.listFileMessages).mockResolvedValue({ items: [], limit: 50, has_more: false });
    const { stream, unmount } = await starter();
    fireEvent.click(screen.getByRole("button", { name: "Files" }));
    fireEvent.click(screen.getByRole("button", { name: "Outputs" }));
    const source = await within(
      document.getElementById("file-manager-panel") as HTMLElement,
    ).findByRole("button", { name: file.name });
    const list = source.closest("[data-file-viewport]") as HTMLElement;
    list.setPointerCapture = vi.fn();
    list.hasPointerCapture = () => false;
    const world = document.querySelector("[data-canvas-world]") as HTMLElement;
    Object.defineProperty(document, "elementFromPoint", { configurable: true, value: () => world });
    try {
      fireEvent.click(source, { ctrlKey: true, detail: 1 });
      fireEvent.click(screen.getByRole("button", { name: second.name }), {
        ctrlKey: true,
        detail: 1,
      });
      const drag = (cancel = false) => {
        fireEvent.pointerDown(source, { button: 0, clientX: 40, clientY: 50 });
        fireEvent.pointerMove(window, { clientX: 600, clientY: 500 });
        if (cancel) fireEvent.keyDown(window, { key: "Escape" });
        fireEvent.pointerUp(window, { clientX: 600, clientY: 500 });
      };
      drag(true);
      expect(stream.canvas.getSnapshot().document.items).toHaveLength(0);
      world.dataset.zoom = "2";
      world.getBoundingClientRect = () => new DOMRect(100, 60, 0, 0);
      drag();
      await waitFor(() => expect(stream.canvas.getSnapshot().document.items).toHaveLength(2));
      const [first, last] = stream.canvas.getSnapshot().document.items;
      expect(first).toMatchObject({ kind: "file", x: 110, y: 100, file: { path: file.path } });
      expect(last).toMatchObject({ kind: "file", x: 422, y: 100, file: { path: second.path } });
      expect(api.uploadFile).not.toHaveBeenCalled();
      act(() => stream.canvas.undo());
      expect(stream.canvas.getSnapshot().document.items).toHaveLength(0);
      await act(() => stream.canvas.flush());
    } finally {
      Reflect.deleteProperty(document, "elementFromPoint");
      unmount();
    }
  });

  it("retains an empty-board video draft as the first file is added and lets the owner change references", async () => {
    const { stream, unmount, form, prompt, controls, run } = await starter();
    fireEvent.click(controls.getByRole("combobox", { name: "Creation output type" }));
    fireEvent.click(await screen.findByRole("option", { name: "Video" }));
    fireEvent.change(prompt, { target: { value: "A slow camera pan" } });
    fireEvent.click(screen.getByRole("button", { name: "Add reference.png to canvas" }));
    await controls.findByText("reference.png");
    expect(screen.getByRole("form", { name: "Create with Morph" })).toBe(form);
    expect(prompt.value).toBe("A slow camera pan");
    expect(controls.getByRole("heading", { name: "Create video" })).toBeTruthy();
    fireEvent.click(controls.getByRole("button", { name: "Remove reference reference.png" }));
    expect(controls.queryByText("reference.png")).toBeNull();
    expect(stream.canvas.getSnapshot().document.items).toHaveLength(1);
    const add = controls.getByRole("button", { name: "Add references" });
    await userEvent.click(add);
    const picker = within(await screen.findByRole("dialog", { name: "Add references" }));
    const option = picker.getByRole("button", { name: "reference.png" });
    await userEvent.click(option);
    expect(option.getAttribute("aria-pressed")).toBe("true");
    await userEvent.keyboard("{Escape}");
    expect(document.activeElement).toBe(add);
    expect(controls.getByText("reference.png")).toBeTruthy();
    fireEvent.keyDown(prompt, { key: "Enter", metaKey: true, isComposing: true });
    expect(run).not.toHaveBeenCalled();
    fireEvent.keyDown(prompt, { key: "Enter", metaKey: true });
    expect(run).toHaveBeenCalledTimes(1);
    const board = stream.canvas.getSnapshot().document;
    expect(board.items[1]).toMatchObject({
      kind: "generation",
      modality: "video",
      prompt: "A slow camera pan",
    });
    expect(board.edges).toMatchObject([{ source: board.items[0].id, target: board.items[1].id }]);
    expect(stream.getSnapshot().draft).toBe("Existing draft");
    await act(() => stream.canvas.flush());
    unmount();
  });

  it("combines dropped, pasted and picked files without submitting an upload in progress", async () => {
    const { stream, unmount, form, prompt, generate, controls, run } = await starter();
    let finishUpload!: (file: ManagedFile) => void;
    vi.mocked(api.uploadFile).mockReturnValueOnce(
      new Promise<ManagedFile>((resolve) => {
        finishUpload = resolve;
      }),
    );
    const image = (name: string) => new File(["image"], name, { type: "image/png" });
    fireEvent.change(prompt, { target: { value: "Keep all references" } });
    expect(fireEvent.paste(prompt, { clipboardData: { files: [] } })).toBe(true);
    expect(api.uploadFile).not.toHaveBeenCalled();
    expect(generate.disabled).toBe(false);
    fireEvent.drop(form, {
      dataTransfer: { types: ["Files"], files: [image(file.name), image("second.png")] },
    });
    expect(generate.disabled).toBe(true);
    fireEvent.keyDown(prompt, { key: "Enter", ctrlKey: true });
    fireEvent.submit(form);
    expect(run).not.toHaveBeenCalled();
    finishUpload(file);
    await controls.findByText("second.png");
    expect(controls.getByText(file.name)).toBeTruthy();
    expect(generate.disabled).toBe(false);
    fireEvent.paste(prompt, { clipboardData: { files: [image("third.png")] } });
    await controls.findByText("third.png");
    const picker = screen.getByLabelText("Upload canvas files");
    const pick = vi.spyOn(picker, "click");
    await userEvent.click(controls.getByRole("button", { name: "Add references" }));
    await userEvent.click(screen.getByRole("button", { name: "Upload files" }));
    expect(pick).toHaveBeenCalledOnce();
    fireEvent.change(picker, { target: { files: [image("fourth.png"), image("fifth.png")] } });
    await userEvent.click(await controls.findByRole("button", { name: "+1 more" }));
    expect(controls.getByText("fifth.png")).toBeTruthy();
    expect(controls.getAllByRole("button", { name: /Remove reference / })).toHaveLength(5);
    expect(prompt.value).toBe("Keep all references");
    expect(run).not.toHaveBeenCalled();
    fireEvent.click(generate);
    expect(run).toHaveBeenCalledOnce();
    expect(stream.canvas.getSnapshot().document.edges).toHaveLength(5);
    await act(() => stream.canvas.flush());
    unmount();
  });

  it("retains successful files and only retries failed uploads in the active draft", async () => {
    const { form, controls, prompt, stream, run, unmount } = await starter();
    vi.mocked(api.uploadFile).mockRejectedValueOnce(new Error("Offline"));
    const files = ["retry.png", "ready.png"].map(
      (name) => new File(["x"], name, { type: "image/png" }),
    );
    fireEvent.drop(form, { dataTransfer: { types: ["Files"], files } });
    await controls.findByText("ready.png");
    fireEvent.change(prompt, { target: { value: "Keep my draft" } });
    fireEvent.click(await screen.findByRole("button", { name: "Retry failed uploads" }));
    await controls.findByText("retry.png");
    expect(vi.mocked(api.uploadFile).mock.calls.map(([, item]) => item.name)).toEqual([
      "retry.png",
      "ready.png",
      "retry.png",
    ]);
    expect(controls.getByText("ready.png")).toBeTruthy();
    expect(prompt.value).toBe("Keep my draft");
    expect(run).not.toHaveBeenCalled();
    await act(() => stream.canvas.flush());
    unmount();
  });

  async function serverBoard(items: CanvasItem[], edges: CanvasDocument["edges"] = []) {
    mockCanvasSize();
    vi.mocked(api.runCanvas).mockClear();
    vi.mocked(api.sendTurn).mockClear();
    vi.mocked(api.listCanvas).mockResolvedValue({
      workflow_api: true,
      role: "owner",
      nodes: [
        { id: "board", revision: "saved", updated_at: 1, meta: { ...emptyCanvas(), items, edges } },
      ],
    });
    vi.mocked(api.canvasRuns).mockResolvedValue({ items: [] });
    vi.mocked(api.canvasModels).mockResolvedValue({
      model_catalog: {
        text: [
          {
            key: "",
            model: "text",
            provider: "test",
            adapter: "test",
            configured: true,
            seed: false,
            estimated_cost: null,
            estimated_credits: null,
          },
        ],
        image: [],
        video: [],
        audio: [],
      },
      media: [],
    });
    vi.mocked(api.runCanvas).mockImplementation(async (_session, request) => ({
      id: request.request_id,
      session_id: "session",
      author: "owner",
      revision: "saved",
      updated_at: 1,
      value: {
        status: "completed",
        completed: request.node_ids.length,
        total: request.node_ids.length,
        request,
        steps: request.node_ids.map((id) => ({ node_id: id, status: "completed" })),
      },
    }));
    const view = setup();
    fireEvent.click(screen.getByRole("button", { name: "Canvas" }));
    await screen.findAllByRole("region", { name: /Canvas generation:/ });
    return view;
  }
  const completedText = (
    id: string,
    group?: string,
  ): Extract<CanvasItem, { kind: "generation" }> => ({
    id,
    group,
    kind: "generation",
    modality: "text",
    prompt: "Create a scene",
    x: 0,
    y: 0,
    width: 360,
    height: 440,
    status: "completed",
    active_version: `version-${id}`,
    versions: [
      {
        id: `version-${id}`,
        text: "# Exact selected result\n\n**Markdown**",
        prompt: "Create",
        created_at: 1,
      },
    ],
  });
  type Operation = NonNullable<NonNullable<CanvasGeneration["settings"]>["operation"]>;
  const operations = {
    generate: "text",
    inpaint: "image",
    expand: "image",
    remove_background: "image",
    crop: "image",
    depth: "video",
    agent: "text",
    extract_audio: "audio",
    replace_audio: "video",
    mix_audio: "video",
    add_audio: "video",
    trim_video: "video",
    convert_video: "video",
    merge_video: "video",
    extract_frame: "image",
  } satisfies Record<Operation, CanvasGeneration["modality"]>;

  it.each(Object.keys(operations) as Operation[])(
    "edits %s outside the card and keeps its controls out of the result area",
    async (operation) => {
      const source: CanvasGeneration = {
        ...completedText("source"),
        title: "Footage",
        modality: "video",
        status: "idle",
        versions: [],
        active_version: undefined,
      };
      const pair = ["replace_audio", "mix_audio", "add_audio", "merge_video"].includes(operation);
      const inputs = pair ? [source, { ...source, id: "second", title: "Second clip" }] : [source];
      const { stream, unmount } = await serverBoard(
        [
          ...inputs,
          {
            ...source,
            id: "step",
            x: 400,
            title: "My step",
            modality: operations[operation],
            settings: { operation },
          },
        ],
        inputs.map((input) => ({ id: `${input.id}-step`, source: input.id, target: "step" })),
      );
      const header = screen.getByRole("button", { name: "Select My step" });
      const card = header.closest("[data-canvas-item]");
      if (!card) throw new Error("Missing step");
      const run = vi.spyOn(stream.canvasWorkflow, "run").mockResolvedValue();
      fireEvent.keyDown(header, { key: "Enter" });
      const dialog = screen.getByRole("dialog", { name: "My step" });
      expect(dialog.closest("[data-canvas-world]")).toBeNull();
      expect(card.querySelector("textarea, input, [data-generation-sheet]")).toBeNull();
      const controls = within(dialog);
      if (operation === "depth") {
        expect(controls.queryByRole("textbox")).toBeNull();
        expect(controls.getByRole("group", { name: "Depth resolution" })).toBeTruthy();
        expect(controls.getByRole("button", { name: "Extract depth" })).toHaveProperty(
          "disabled",
          false,
        );
      } else if (operation === "agent") {
        expect(controls.getByRole("textbox", { name: "Agent task instructions" })).toBeTruthy();
      } else if (
        ["generate", "inpaint", "expand", "remove_background", "crop"].includes(operation)
      ) {
        expect(controls.getByRole("textbox", { name: "Generation node prompt" })).toBeTruthy();
        expect(controls.getByRole("button", { name: "Generation settings" })).toBeTruthy();
      } else {
        expect(controls.queryByRole("textbox")).toBeNull();
        expect(controls.getByRole("button", { name: "Process" })).toHaveProperty("disabled", false);
        if (pair) expect(controls.getByRole("button", { name: "Swap" })).toBeTruthy();
        if (operation === "trim_video" || operation === "extract_frame")
          expect(controls.getByLabelText("Start (s)")).toBeTruthy();
        if (operation === "trim_video") expect(controls.getByLabelText("Length (s)")).toBeTruthy();
      }
      fireEvent.keyDown(dialog, { key: "Escape" });
      expect(screen.queryByRole("dialog", { name: "My step" })).toBeNull();
      expect(card.querySelector("textarea, input")).toBeNull();
      expect(run).not.toHaveBeenCalled();
      expect(stream.canvas.getSnapshot().dirty).toBe(false);
      unmount();
    },
  );

  it("renames a card in Properties and the selection toolbar without invalidating its results", async () => {
    const source = {
      ...completedText("source"),
      modality: "video" as const,
      versions: [],
      active_version: undefined,
    };
    const { stream, unmount } = await serverBoard(
      [source, { ...completedText("target"), title: "Story" }],
      [{ id: "wire", source: "source", target: "target", type: "video" }],
    );
    const board = () => stream.canvas.getSnapshot().document;
    fireEvent.keyDown(screen.getByRole("button", { name: /Select video generation/i }), {
      key: "Enter",
    });
    fireEvent.click(screen.getByRole("button", { name: "Open item properties" }));
    const name = screen.getByLabelText<HTMLInputElement>("Card name");
    name.focus();
    fireEvent.change(name, { target: { value: "  雨夜站台  " } });
    fireEvent.keyDown(name, { key: "Enter" });
    expect(screen.getByRole("button", { name: "Select 雨夜站台" })).toBeTruthy();
    expect(board().items[0]).toMatchObject({ ...source, title: "雨夜站台" });
    expect(board().items[1]).toMatchObject({ status: "completed" });
    fireEvent.click(screen.getByRole("button", { name: "Rename" }));
    const popover = within(await screen.findByRole("dialog", { name: "Rename" }));
    const field = popover.getByLabelText("Card name");
    fireEvent.change(field, { target: { value: "Station" } });
    fireEvent.keyDown(field, { key: "Enter" });
    expect(screen.getByRole("button", { name: "Select Station" })).toBeTruthy();
    expect(screen.getByLabelText("Card name")).toHaveProperty("value", "Station");
    expect(board().edges).toEqual([
      { id: "wire", source: "source", target: "target", type: "video" },
    ]);
    const updated = screen.getByLabelText<HTMLInputElement>("Card name");
    updated.focus();
    fireEvent.change(updated, { target: { value: "Cancel" } });
    fireEvent.keyDown(updated, { key: "Escape" });
    expect(updated.value).toBe("Station");
    fireEvent.change(updated, { target: { value: "   " } });
    fireEvent.blur(updated);
    expect(board().items[0].title).toBe("Station");
    act(() => stream.canvas.undo());
    expect(board().items[0].title).toBe("雨夜站台");
    unmount();
  });

  it("picks a named input at the caret, excludes cycles and reuses the edge in Properties", async () => {
    const { stream, unmount } = await serverBoard(
      [
        { ...completedText("night"), title: "站台", prompt: "Night" },
        { ...completedText("dawn"), title: "站台", prompt: "Sunrise" },
        { ...completedText("target"), title: "Shot" },
        { ...completedText("child"), title: "Next shot" },
      ],
      [{ id: "later", source: "target", target: "child", type: "text" }],
    );
    const run = vi.spyOn(stream.canvasWorkflow, "run").mockResolvedValue();
    fireEvent.keyDown(screen.getByRole("button", { name: "Select Shot" }), { key: "Enter" });
    const input = screen.getByLabelText<HTMLTextAreaElement>("Generation node prompt");
    fireEvent.change(input, {
      target: { value: "参考@，平移", selectionStart: 3, selectionEnd: 3 },
    });
    const list = await screen.findByRole("listbox", { name: "Matching canvas cards" });
    expect(within(list).getAllByRole("option")).toHaveLength(2);
    fireEvent.compositionStart(input);
    fireEvent.change(input, { target: { value: "参考@zhan" } });
    fireEvent.keyDown(input, { key: "Enter", isComposing: true });
    expect(screen.queryByRole("listbox")).toBeNull();
    fireEvent.change(input, {
      target: { value: "参考@站，平移", selectionStart: 4, selectionEnd: 4 },
    });
    fireEvent.compositionEnd(input);
    expect(await screen.findAllByRole("option")).toHaveLength(2);
    fireEvent.keyDown(input, { key: "ArrowDown" });
    fireEvent.keyDown(input, { key: "Enter" });
    expect(input.value).toBe("参考@站台，平移");
    expect(input.selectionStart).toBe(5);
    const board = () => stream.canvas.getSnapshot().document;
    expect(board().edges?.[1]).toMatchObject({ source: "dawn", target: "target", type: "text" });
    act(() => stream.canvas.undo());
    expect(board().edges).toHaveLength(1);
    expect(input.value).toBe("参考@站，平移");
    act(() => stream.canvas.redo());
    fireEvent.change(input, { target: { value: "@" } });
    fireEvent.keyDown(input, { key: "Escape" });
    expect(screen.queryByRole("listbox")).toBeNull();
    expect(screen.getByRole("dialog", { name: "Shot" })).toBeTruthy();
    fireEvent.click(screen.getByRole("button", { name: "Open item properties" }));
    const prompt = screen.getByLabelText<HTMLTextAreaElement>("Properties prompt");
    fireEvent.change(prompt, { target: { value: "Use @dawn" } });
    fireEvent.click(await screen.findByRole("option", { name: /Sunrise/ }));
    expect(prompt.value).toBe("Use @站台 ");
    expect(board().edges).toHaveLength(2);
    expect(run).not.toHaveBeenCalled();
    unmount();
  });

  it("only mentions eligible sources and keeps email addresses and mentions in other prompts out of the results", async () => {
    const { stream, unmount } = await serverBoard([
      { ...completedText("source"), title: "Station" },
      { ...completedText("other"), title: "Outro", prompt: "Continue @Station" },
      { ...completedText("locked"), title: "Station copy", locked: true },
      { ...completedText("busy"), title: "Station preview" },
      { ...completedText("target"), title: "New shot" },
    ]);
    const runner = stream.canvasWorkflow;
    vi.spyOn(runner, "getSnapshot").mockReturnValue({
      ...runner.getSnapshot(),
      running: true,
      current: "busy",
      active: ["busy"],
      steps: [{ node_id: "busy", status: "running" }],
    });
    fireEvent.keyDown(screen.getByRole("button", { name: "Select New shot" }), { key: "Enter" });
    const input = screen.getByLabelText("Generation node prompt");
    fireEvent.change(input, { target: { value: "address@example.org" } });
    expect(screen.queryByRole("listbox")).toBeNull();
    fireEvent.change(input, { target: { value: "Use @station" } });
    expect(await screen.findAllByRole("option")).toHaveLength(1);
    fireEvent.keyDown(input, { key: "Enter" });
    expect(stream.canvas.getSnapshot().document.edges).toMatchObject([
      { source: "source", target: "target" },
    ]);
    unmount();
  });

  it("adds @ cards to both creation forms without submitting on picker confirmation", async () => {
    const { stream, unmount } = await serverBoard([
      { ...completedText("a"), title: "Garden view" },
      { ...completedText("b"), title: "Sky" },
    ]);
    const run = vi.spyOn(stream.canvasWorkflow, "run").mockResolvedValue();
    fireEvent.click(screen.getByRole("button", { name: "Start a creation" }));
    const input = screen.getByLabelText<HTMLTextAreaElement>("Creative direction");
    fireEvent.change(input, { target: { value: "Use @garden vi" } });
    fireEvent.keyDown(input, { key: "Enter" });
    expect(input.value).toBe("Use @Garden view ");
    expect(screen.getByRole("button", { name: "Remove reference Garden view" })).toBeTruthy();
    expect(api.sendTurn).not.toHaveBeenCalled();
    await chooseCreationTool("Generate text");
    const typed = screen.getByLabelText<HTMLTextAreaElement>("Creative direction");
    fireEvent.change(typed, { target: { value: "Use @Garden view and @sky" } });
    fireEvent.keyDown(typed, { key: "Tab" });
    expect(typed.value).toBe("Use @Garden view and @Sky ");
    expect(screen.getByRole("button", { name: "Remove reference Sky" })).toBeTruthy();
    expect(run).not.toHaveBeenCalled();
    fireEvent.keyDown(typed, { key: "Enter", metaKey: true });
    expect(stream.canvas.getSnapshot().document.edges?.map((edge) => edge.source)).toEqual([
      "a",
      "b",
    ]);
    expect(run).toHaveBeenCalledOnce();
    unmount();
  });

  it("shows locked Agent instructions through read-only properties", async () => {
    const { stream, unmount } = await serverBoard([
      completedText("source"),
      {
        ...completedText("step"),
        title: "Locked agent",
        settings: { operation: "agent" },
        locked: true,
      },
    ]);
    const card = screen.getByRole("region", { name: "Canvas task: Locked agent" });
    fireEvent.keyDown(within(card).getByRole("button", { name: "Select Locked agent" }), {
      key: "Enter",
    });
    expect(screen.getByLabelText("Properties prompt")).toHaveProperty("disabled", true);
    expect(screen.getByLabelText("Card name")).toHaveProperty("disabled", true);
    expect(screen.getByRole("button", { name: "Rename" })).toHaveProperty("disabled", true);
    expect(screen.queryByRole("dialog", { name: "Locked agent" })).toBeNull();
    expect(within(card).queryByRole("textbox")).toBeNull();
    expect(stream.canvas.getSnapshot().dirty).toBe(false);
    unmount();
  });

  it("edits depth settings, requires one video and runs just the configured card", async () => {
    vi.mocked(api.saveCanvas).mockResolvedValue({ id: "board", revision: "updated" });
    const { stream, unmount } = await serverBoard([
      { ...completedText("source"), title: "Footage", modality: "video" },
      {
        ...completedText("step"),
        title: "Depth map",
        modality: "video",
        settings: { operation: "depth" },
        x: 400,
      },
    ]);
    const run = vi.spyOn(stream.canvasWorkflow, "run").mockResolvedValue();
    fireEvent.keyDown(screen.getByRole("button", { name: "Select Depth map" }), { key: "Enter" });
    const editor = within(screen.getByRole("dialog", { name: "Depth map" }));
    const extract = editor.getByRole("button", { name: "Extract depth" });
    expect(extract).toHaveProperty("disabled", true);
    fireEvent.click(editor.getByRole("button", { name: "Add workflow input" }));
    const menu = await screen.findByRole("dialog", { name: "Choose workflow input" });
    fireEvent.click(within(menu).getByText("Footage"));
    fireEvent.click(editor.getByRole("button", { name: "480p" }));
    fireEvent.change(editor.getByLabelText("Start (s)"), { target: { value: "2" } });
    fireEvent.change(editor.getByLabelText("Duration (s)"), { target: { value: "3" } });
    expect(stream.canvas.getSnapshot().document.items[1]).toMatchObject({
      settings: { operation: "depth", size: "480p", start_time: 2, duration: 3 },
    });
    fireEvent.click(extract);
    expect(run).toHaveBeenCalledExactlyOnceWith(["step"], undefined);
    expect(screen.queryByRole("dialog", { name: "Depth map" })).toBeNull();
    await act(() => stream.canvas.flush());
    unmount();
  });

  it("swaps picture and sound sources without submitting either video", async () => {
    const video = (id: string) => ({
      ...completedText(id),
      title: id,
      modality: "video" as const,
      versions: [],
      active_version: undefined,
      status: "idle" as const,
    });
    vi.mocked(api.saveCanvas).mockResolvedValue({ id: "board", revision: "updated" });
    const { stream, unmount } = await serverBoard(
      [
        video("A"),
        video("B"),
        {
          ...video("replace"),
          title: "Replace audio",
          prompt: "Replace audio",
          settings: { operation: "replace_audio" },
        },
      ],
      [
        { id: "picture", source: "A", target: "replace", role: "subject" },
        { id: "sound", source: "B", target: "replace", role: "reference" },
      ],
    );
    expect(screen.queryByRole("button", { name: "Picture A" })).toBeNull();
    fireEvent.keyDown(screen.getByRole("button", { name: "Select Replace audio" }), {
      key: "Enter",
    });
    expect(screen.getByRole("button", { name: "Picture A" })).toBeTruthy();
    fireEvent.click(screen.getByRole("button", { name: "Swap" }));
    expect(screen.getByRole("button", { name: "Picture B" })).toBeTruthy();
    expect(screen.getByRole("button", { name: "Audio A" })).toBeTruthy();
    await act(() => stream.canvas.flush());
    expect(
      stream.canvas.getSnapshot().document.edges?.find((edge) => edge.role === "subject")?.source,
    ).toBe("B");
    expect(api.runCanvas).not.toHaveBeenCalled();
    expect(api.sendTurn).not.toHaveBeenCalled();
    unmount();
  });
  it.each(["text", "image", "video", "audio"] as const)(
    "shows motion only during active %s generation",
    async (modality) => {
      const { stream, container, unmount } = await serverBoard([
        {
          ...completedText("step"),
          modality,
          status: "idle",
          versions: [],
          active_version: undefined,
        },
      ]);
      const runner = stream.canvasWorkflow;
      const baseline = runner.getSnapshot();
      const snapshot = vi.spyOn(runner, "getSnapshot");
      const show = (remoteStatus: "queued" | "running" | "cancelling" | "cancelled") => {
        const running = remoteStatus !== "cancelled";
        snapshot.mockReturnValue({
          ...baseline,
          running,
          remoteStatus,
          current: running ? "step" : null,
          active: running ? ["step"] : [],
          total: 1,
          steps: [
            {
              node_id: "step",
              status: remoteStatus === "queued" ? "pending" : running ? "running" : "cancelled",
              agent_id: "/root/test",
            },
          ],
        });
        fireEvent.click(
          screen.getByRole("button", { name: /^(Expand|Collapse) generation controls/ }),
        );
      };
      show("queued");
      expect(screen.getByText("Queued…")).toBeTruthy();
      expect(container.querySelector(".canvas-generation-glow")).toBeNull();
      const timer = screen.getByTitle(/Elapsed time/);
      show("running");
      expect(screen.getByTitle(/Elapsed time/)).toBe(timer);
      expect(container.querySelector(".canvas-generation-scan")).toBeTruthy();
      expect(container.querySelector(".canvas-generation-glow")).toBeTruthy();
      expect(screen.getByRole("button", { name: "Stop this branch" })).toBeTruthy();
      show("cancelling");
      expect(within(screen.getByRole("application")).getByText("Stopping…")).toBeTruthy();
      expect(container.querySelector(".canvas-generation-scan")).toBeNull();
      show("cancelled");
      expect(screen.getByText("Branch stopped")).toBeTruthy();
      expect(screen.queryByTitle(/Elapsed time/)).toBeNull();
      unmount();
    },
  );
  it("keeps the existing result readable during regeneration", async () => {
    const { stream, container, unmount } = await serverBoard([completedText("step")]);
    const runner = stream.canvasWorkflow;
    const result = await screen.findByText("Exact selected result");
    vi.spyOn(runner, "getSnapshot").mockReturnValue({
      ...runner.getSnapshot(),
      running: true,
      current: "step",
      active: ["step"],
      total: 1,
    });
    fireEvent.click(screen.getByRole("button", { name: "Expand generation controls" }));
    expect(screen.getByText("Exact selected result")).toBe(result);
    expect(container.querySelector(".canvas-generation-scan")).toBeNull();
    expect(container.querySelector(".canvas-generation-glow.pointer-events-none")).toBeTruthy();
    unmount();
  });
  it("turns a frame into a numbered storyboard and folds it without submitting a turn", async () => {
    const { unmount } = await serverBoard([
      { kind: "frame", title: "Scene", id: "scene", x: -24, y: -48, width: 848, height: 520 },
      { ...completedText("first", "scene"), title: "First shot" },
      { ...completedText("second", "scene"), title: "Second shot", x: 400 },
    ]);
    fireEvent.keyDown(screen.getByRole("button", { name: "Select Scene" }), { key: "Enter" });
    expect(screen.queryByText("1 selected")).toBeNull();
    fireEvent.click(screen.getByRole("button", { name: "Frame tools" }));
    fireEvent.click(await screen.findByRole("button", { name: "Storyboard" }));
    expect(await screen.findByText("01")).toBeTruthy();
    expect(screen.getByText("02")).toBeTruthy();
    fireEvent.click(screen.getByRole("button", { name: "Collapse frame" }));
    expect(screen.queryByRole("button", { name: "Select First shot" })).toBeNull();
    fireEvent.click(screen.getByRole("button", { name: "Expand frame" }));
    expect(screen.getByRole("button", { name: "Select First shot" })).toBeTruthy();
    expect(api.runCanvas).not.toHaveBeenCalled();
    expect(api.sendTurn).not.toHaveBeenCalled();
    unmount();
  });
  it("uses the same message icon in the selection toolbar and context menu", async () => {
    const { unmount } = await serverBoard([{ ...completedText("source"), title: "Brief" }]);
    const header = screen.getByRole("button", { name: "Select Brief" });
    fireEvent.keyDown(header, { key: "Enter" });
    const toolbar = screen.getByRole("button", { name: "Use in message" });
    expect(toolbar.querySelector(".lucide-message-circle-plus")).not.toBeNull();
    fireEvent.contextMenu(header, { clientX: 200, clientY: 120 });
    const item = screen.getByRole("menuitem", { name: "Use in message" });
    expect(item.querySelector(".lucide-message-circle-plus")).not.toBeNull();
    unmount();
  });
  it("adds the exact selected text result and version identity to Chat on the current server path", async () => {
    const { stream, unmount } = await serverBoard([
      {
        ...completedText("unselected"),
        title: "Same title",
        versions: [
          { id: "version-unselected", text: "Other card", prompt: "Create", created_at: 1 },
        ],
      },
      {
        ...completedText("selected"),
        title: "Same title",
        versions: [
          ...(completedText("selected").versions ?? []),
          {
            id: "newest-result",
            text: "Unselected newer version",
            prompt: "Changed",
            created_at: 2,
          },
        ],
      },
    ]);
    fireEvent.keyDown(screen.getAllByRole("button", { name: "Select Same title" })[1], {
      key: "Enter",
    });
    fireEvent.click(screen.getByRole("button", { name: "Use in message" }));
    expect(stream.getSnapshot().draft).toContain("Existing draft");
    expect(stream.getSnapshot().draft).toBe("Existing draft");
    expect(stream.getSnapshot().resources).toHaveLength(1);
    expect(stream.getSnapshot().resources?.[0].resource).toMatchObject({
      name: "Same title",
      kind: "generation",
      uri: "morph-canvas://session/selected?version=version-selected",
    });
    expect(api.runCanvas).not.toHaveBeenCalled();
    expect(api.sendTurn).not.toHaveBeenCalled();
    unmount();
  });
  it("rejects a frame with an unavailable generated result without partially appending references", async () => {
    const { stream, unmount } = await serverBoard([
      { id: "frame", kind: "frame", title: "Selected frame", x: 0, y: 0, width: 600, height: 600 },
      completedText("available", "frame"),
      {
        ...completedText("missing", "frame"),
        modality: "image",
        title: "Missing result",
        active_version: "missing-version",
        versions: [{ id: "missing-version", file_id: "gone", prompt: "Create", created_at: 1 }],
      },
    ]);
    stream.attach(file);
    const before = stream.getSnapshot();
    fireEvent.keyDown(screen.getByRole("button", { name: "Select Selected frame" }), {
      key: "Enter",
    });
    fireEvent.click(screen.getByRole("button", { name: "Use in message" }));
    expect(
      await screen.findByText(/The selected result for Missing result is unavailable/),
    ).toBeTruthy();
    expect(stream.getSnapshot().draft).toBe(before.draft);
    expect(stream.getSnapshot().files).toBe(before.files);
    expect(api.sendTurn).not.toHaveBeenCalled();
    unmount();
  });
  it("rejects an oversized generated frame selection atomically on the current server path", async () => {
    const items: CanvasItem[] = [
      { id: "frame", kind: "frame", title: "Selected frame", x: 0, y: 0, width: 600, height: 600 },
    ];
    for (let index = 0; index < 17; index++) {
      const id = `image-${index}`;
      const fileId = `file-${index}`;
      items.push(
        {
          ...completedText(id, "frame"),
          modality: "image",
          versions: [{ id: `version-${id}`, file_id: fileId, prompt: "Create", created_at: 1 }],
        },
        {
          id: fileId,
          kind: "file",
          file: { ...file, type: "file", path: `${index}.png` },
          x: 0,
          y: 0,
          width: 280,
          height: 240,
        },
      );
    }
    const { stream, unmount } = await serverBoard(items);
    const before = stream.getSnapshot();
    fireEvent.keyDown(screen.getByRole("button", { name: "Select Selected frame" }), {
      key: "Enter",
    });
    fireEvent.click(screen.getByRole("button", { name: "Use in message" }));
    expect(await screen.findByText(/Selection exceeds the message limit of 16 files/)).toBeTruthy();
    expect(stream.getSnapshot().draft).toBe(before.draft);
    expect(stream.getSnapshot().files).toBe(before.files);
    expect(api.sendTurn).not.toHaveBeenCalled();
    unmount();
  });
  it("attaches the current generated image version without replacing the existing draft or attachments", async () => {
    const output: CanvasItem = {
      id: "chosen-file",
      kind: "file",
      file: { ...file, type: "file" },
      x: 0,
      y: 0,
      width: 280,
      height: 240,
    };
    const generation: CanvasItem = {
      ...completedText("image"),
      kind: "generation",
      modality: "image",
      active_version: "chosen",
      versions: [{ id: "chosen", file_id: output.id, prompt: "Create", created_at: 1 }],
    };
    const { stream, unmount } = await serverBoard([generation, output]);
    stream.attach({ ...file, path: "existing.png" });
    fireEvent.keyDown(screen.getByRole("button", { name: "Select image generation" }), {
      key: "Enter",
    });
    fireEvent.click(screen.getByRole("button", { name: "Use in message" }));
    expect(stream.getSnapshot().files.map((entry) => entry.file.path)).toEqual(["existing.png"]);
    expect(stream.getSnapshot().draft).toBe("Existing draft");
    expect(stream.getSnapshot().resources?.[0].resource).toMatchObject({
      uri: "morph-canvas://session/image?version=chosen",
      file: { path: file.path },
    });
    expect(api.runCanvas).not.toHaveBeenCalled();
    unmount();
  });
  it("disables implicit full-board execution for a selected note while keeping explicit Run entire workflow", async () => {
    const { stream, unmount } = await serverBoard([
      completedText("result"),
      { id: "brief", kind: "note", text: "Brief", x: 0, y: 0, width: 280, height: 220 },
    ]);
    fireEvent.keyDown(screen.getByRole("button", { name: "Select note" }), { key: "Enter" });
    const primary = screen.getByRole("button", { name: "Run selected" }) as HTMLButtonElement;
    expect(primary.disabled).toBe(true);
    fireEvent.click(primary);
    expect(api.runCanvas).not.toHaveBeenCalled();
    fireEvent.click(screen.getByRole("button", { name: "Workflow run options" }));
    const menu = await screen.findByRole("dialog", { name: "Run workflow" });
    expect(within(menu).getByText("This selection has no generation steps.")).toBeTruthy();
    fireEvent.click(within(menu).getByRole("button", { name: /Run entire workflow/ }));
    await waitFor(() => expect(api.runCanvas).toHaveBeenCalledOnce());
    expect(vi.mocked(api.runCanvas).mock.calls[0][1].node_ids).toEqual(["result"]);
    expect(stream.canvas.getSnapshot().serverRuns).toBe(true);
    unmount();
  });
  it("runs only nested generation children of a selected frame and previews its dependency scope", async () => {
    const inside = { ...completedText("inside", "nested"), title: "Selected scene" };
    const upstream = { ...completedText("upstream"), title: "Required brief" };
    const items: CanvasItem[] = [
      {
        id: "frame",
        kind: "frame",
        title: "Selected chapter",
        x: 0,
        y: 0,
        width: 600,
        height: 600,
      },
      {
        id: "nested",
        kind: "frame",
        title: "Nested scene",
        group: "frame",
        x: 20,
        y: 20,
        width: 500,
        height: 500,
      },
      inside,
      upstream,
      { ...completedText("outside"), title: "Unrelated scene", x: 800 },
    ];
    const { unmount } = await serverBoard(items, [
      { id: "dependency", source: upstream.id, target: inside.id },
    ]);
    fireEvent.keyDown(screen.getByRole("button", { name: "Select Selected chapter" }), {
      key: "Enter",
    });
    fireEvent.click(screen.getByRole("button", { name: "Workflow run options" }));
    const menu = await screen.findByRole("dialog", { name: "Run workflow" });
    const scope = within(menu).getByRole("region", { name: "Workflow execution scope" });
    expect(within(scope).getByText("Selected scene")).toBeTruthy();
    expect(within(scope).getByText("Required brief")).toBeTruthy();
    expect(within(scope).queryByText("Unrelated scene")).toBeNull();
    await userEvent.keyboard("{Escape}");
    fireEvent.click(screen.getByRole("button", { name: "Run selected" }));
    await waitFor(() => expect(api.runCanvas).toHaveBeenCalledOnce());
    expect(vi.mocked(api.runCanvas).mock.calls[0][1].node_ids).toEqual(["inside"]);
    unmount();
  });
  it("edits the selected step, reorders only its inputs and revises the chosen result from Properties", async () => {
    vi.mocked(api.saveCanvas).mockResolvedValue({ id: "board", revision: "updated" });
    const target = completedText("target");
    const { stream, unmount } = await serverBoard(
      [
        { ...completedText("a"), title: "First" },
        { ...completedText("b"), title: "Second" },
        {
          ...target,
          title: "Story",
          versions: [
            ...(target.versions ?? []),
            { id: "other", text: "Alternate", prompt: "Create", created_at: 2 },
          ],
        },
      ],
      [
        { id: "first", source: "a", target: "target", type: "text", strength: 0.5 },
        { id: "other", source: "a", target: "b", type: "text" },
        { id: "second", source: "b", target: "target", type: "text" },
      ],
    );
    const run = vi.spyOn(stream.canvasWorkflow, "run").mockResolvedValue();
    fireEvent.keyDown(screen.getByRole("button", { name: "Select Story" }), { key: "Enter" });
    fireEvent.click(screen.getByRole("button", { name: "Open item properties" }));
    const panel = within(await screen.findByRole("complementary", { name: "Canvas properties" }));
    fireEvent.keyDown(panel.getByLabelText("Reorder First"), { key: "ArrowDown" });
    expect(stream.canvas.getSnapshot().document.edges?.map((e) => e.id)).toEqual([
      "second",
      "other",
      "first",
    ]);
    expect(stream.canvas.getSnapshot().document.edges?.at(-1)?.strength).toBe(0.5);
    fireEvent.click(panel.getByLabelText("Use version 2 in properties"));
    const prompt = panel.getByLabelText("Properties prompt");
    fireEvent.change(prompt, { target: { value: "" } });
    expect((panel.getByLabelText("Revise from properties") as HTMLButtonElement).disabled).toBe(
      true,
    );
    fireEvent.change(prompt, { target: { value: "Continue the scene" } });
    expect(stream.canvas.getSnapshot().document.items.find((i) => i.id === "target")).toMatchObject(
      { prompt: "Continue the scene", active_version: "other" },
    );
    expect(run).not.toHaveBeenCalled();
    fireEvent.click(panel.getByLabelText("Revise from properties"));
    expect(run).toHaveBeenCalledWith(["target"], { nodeId: "target", versionId: "other" });
    unmount();
  });
  it("keeps unrelated properties editable while another planned step is running", async () => {
    const { stream, unmount } = await serverBoard([
      { ...completedText("running"), title: "Running step" },
      { ...completedText("unrelated"), title: "Unrelated step" },
    ]);
    const runner = stream.canvasWorkflow;
    vi.spyOn(runner, "getSnapshot").mockReturnValue({
      ...runner.getSnapshot(),
      running: true,
      current: "running",
      active: ["running"],
      total: 1,
      steps: [{ node_id: "running", status: "running" }],
    });
    fireEvent.keyDown(screen.getByRole("button", { name: "Select Unrelated step" }), {
      key: "Enter",
    });
    fireEvent.click(screen.getByRole("button", { name: "Open item properties" }));
    let properties = await screen.findByRole("complementary", { name: "Canvas properties" });
    expect(
      (
        within(properties)
          .getByLabelText("Generation output type")
          .closest("fieldset") as HTMLFieldSetElement
      ).disabled,
    ).toBe(false);
    fireEvent.keyDown(screen.getByRole("button", { name: "Select Running step" }), {
      key: "Enter",
    });
    fireEvent.click(screen.getByRole("button", { name: "Open item properties" }));
    properties = await screen.findByRole("complementary", { name: "Canvas properties" });
    expect(
      (
        within(properties)
          .getByLabelText("Generation output type")
          .closest("fieldset") as HTMLFieldSetElement
      ).disabled,
    ).toBe(true);
    unmount();
  });
  it.each([
    ["ask_user", "Awaiting your reply"],
    ["approval_required", "Awaiting approval"],
  ])("shows %s only for the matching workflow turn", async (event, label) => {
    const { stream, unmount } = await serverBoard([{ ...completedText("step"), title: "Brief" }]);
    const runner = stream.canvasWorkflow;
    const snapshot = {
      ...runner.getSnapshot(),
      running: true,
      current: "step",
      active: ["step"],
      total: 1,
      workflowTurn: "mine",
      steps: [{ node_id: "step", status: "running" }],
    };
    vi.spyOn(runner, "getSnapshot").mockReturnValue(snapshot);
    const send = (turn: string) =>
      act(() =>
        stream.receive({
          id: 0,
          event,
          data: JSON.stringify({
            turn_id: turn,
            message: "Confirm?",
            data:
              event === "ask_user"
                ? {
                    request_id: turn,
                    question: "Proceed?",
                    choices: ["yes", "no"],
                    selection_mode: "single",
                    min_choices: 1,
                    max_choices: 1,
                    recommended_indices: [0],
                    response_policy: "required",
                  }
                : { tool: "exec", args: { command: "ls" } },
          }),
        }),
      );
    fireEvent.keyDown(screen.getByRole("button", { name: "Select Brief" }), { key: "Enter" });
    const bar = within(await screen.findByRole("region", { name: "Canvas notifications" }));
    send("other");
    expect(bar.queryByText(label)).toBeNull();
    expect(bar.getByText("Writing text")).toBeTruthy();
    expect(bar.queryByRole("progressbar")).toBeNull();
    send("mine");
    expect(await bar.findByText(label)).toBeTruthy();
    expect(bar.queryByRole("button", { name: "View chat" })).toBeNull();
    fireEvent.click(bar.getByText(label));
    expect(bar.getByRole("button", { name: "Locate Brief" })).toBeTruthy();
    expect(bar.queryByRole("button", { name: "View chat" })).toBeNull();
    unmount();
  });
  it("shows completed steps, locates the selected step and stops the workflow", async () => {
    const { stream, unmount } = await serverBoard([
      { ...completedText("a"), title: "First" },
      { ...completedText("b"), title: "Second" },
    ]);
    const runner = stream.canvasWorkflow;
    vi.spyOn(runner, "getSnapshot").mockReturnValue({
      ...runner.getSnapshot(),
      running: true,
      current: "b",
      active: ["b"],
      total: 2,
      completed: 1,
      steps: [
        { node_id: "a", status: "completed" },
        { node_id: "b", status: "running" },
      ],
    });
    const stop = vi.spyOn(runner, "cancel").mockResolvedValue(undefined);
    fireEvent.keyDown(screen.getByRole("button", { name: "Select First" }), { key: "Enter" });
    const bar = within(await screen.findByRole("region", { name: "Canvas notifications" }));
    expect(bar.getByRole("progressbar").getAttribute("value")).toBe("1");
    fireEvent.click(bar.getByText("Running workflow"));
    fireEvent.click(bar.getByRole("button", { name: "Locate Second" }));
    expect(bar.queryByText("Second")).toBeNull();
    expect(screen.getByRole("button", { name: "Select Second", pressed: true })).toBeTruthy();
    expect(screen.getByRole("button", { name: "Select First", pressed: false })).toBeTruthy();
    fireEvent.click(bar.getByRole("button", { name: "Stop workflow" }));
    expect(stop).toHaveBeenCalledOnce();
    unmount();
  });
  it("puts the sole failure under its card and locates it again after panning", async () => {
    localStorage.setItem("morph.canvas.view.session", JSON.stringify({ x: 0, y: 0, zoom: 0.5 }));
    const target = { ...completedText("a19", "group"), title: "Newsstand", x: 4000, y: 2000 };
    const { stream, unmount } = await serverBoard([
      { ...completedText("other"), title: "Other" },
      {
        kind: "frame",
        id: "group",
        title: "Street",
        collapsed: true,
        x: 3900,
        y: 1900,
        width: 600,
        height: 700,
      },
      target,
    ]);
    const error =
      "Chat ended before all Canvas results were recorded. Check the conversation before retrying.";
    const runner = stream.canvasWorkflow;
    vi.spyOn(runner, "getSnapshot").mockReturnValue({
      ...runner.getSnapshot(),
      remoteStatus: "failed",
      error,
      total: 1,
      steps: [{ node_id: target.id, status: "failed" }],
    });
    fireEvent.keyDown(screen.getByRole("button", { name: "Select Other" }), { key: "Enter" });
    const area = screen.getByRole("application", { name: "Creative canvas" });
    const world = area.querySelector<HTMLElement>("[data-canvas-world]");
    const bar = within(screen.getByRole("region", { name: "Canvas notifications" }));
    const toggle = bar.getByRole("button", { name: "Workflow failed" });
    expect(screen.queryByRole("button", { name: "Select Newsstand" })).toBeNull();
    fireEvent.click(toggle);
    const row = bar.getByRole("button", { name: "Locate Newsstand" });
    expect(bar.queryByRole("button", { name: "View chat" })).toBeNull();
    expect(bar.getByText(error).closest("button")).toBe(row);
    expect(bar.getByRole("button", { name: "Locate Newsstand", description: /Chat ended/ })).toBe(
      row,
    );
    fireEvent.click(bar.getByText(error));
    expect(toggle.getAttribute("aria-expanded")).toBe("false");
    expect(screen.getByRole("button", { name: "Select Newsstand", pressed: true })).toBeTruthy();
    expect(document.activeElement).toBe(area);
    const centered = world?.style.transform;
    expect(centered).toBe("translate(-1640px, -760px) scale(0.5)");
    fireEvent.wheel(area, { deltaX: 1000, deltaY: 900 });
    expect(world?.style.transform).not.toBe(centered);
    fireEvent.click(toggle);
    fireEvent.click(bar.getByText("Newsstand"));
    expect(world?.style.transform).toBe(centered);
    expect(stream.canvas.getSnapshot().dirty).toBe(false);
    expect(api.runCanvas).not.toHaveBeenCalled();
    expect(api.sendTurn).not.toHaveBeenCalled();
    unmount();
  });
  it("keeps the expanded workflow in its own panel when a canvas alert appears", async () => {
    const { stream, unmount } = await serverBoard([{ ...completedText("step"), title: "Cover" }]);
    const runner = stream.canvasWorkflow;
    vi.spyOn(runner, "getSnapshot").mockReturnValue({
      ...runner.getSnapshot(),
      remoteStatus: "failed",
      total: 1,
      steps: [{ node_id: "step", status: "failed", error: "Missing output" }],
    });
    fireEvent.keyDown(screen.getByRole("button", { name: "Select Cover" }), { key: "Enter" });
    const region = screen.getByRole("region", { name: "Canvas notifications" });
    const bar = within(region);
    const toggle = bar.getByRole("button", { name: "Workflow failed" });
    fireEvent.click(toggle);
    const panel = region.firstElementChild;
    expect(panel?.contains(toggle)).toBe(true);
    vi.mocked(api.uploadFile).mockRejectedValueOnce(new Error("Offline"));
    fireEvent.drop(screen.getByRole("application"), {
      dataTransfer: { types: ["Files"], files: [new File(["x"], "cover.png")] },
    });
    const alert = await bar.findByText("cover.png: Offline");
    expect(panel?.contains(alert)).toBe(false);
    expect(panel?.contains(bar.getByText("Missing output"))).toBe(true);
    fireEvent.click(bar.getByRole("button", { name: "Dismiss canvas error" }));
    expect(bar.queryByText("cover.png: Offline")).toBeNull();
    expect(toggle.getAttribute("aria-expanded")).toBe("true");
    unmount();
  });
  it("keeps a common failure separate and uncoded step errors on their own rows", async () => {
    const { stream, unmount } = await serverBoard([
      { ...completedText("a"), title: "First" },
      { ...completedText("b"), title: "Second" },
    ]);
    const runner = stream.canvasWorkflow;
    const error = "The run ended early.";
    const snapshot = {
      ...runner.getSnapshot(),
      error,
      total: 2,
      steps: [
        { node_id: "a", status: "failed", error: "Missing asset" },
        { node_id: "b", status: "failed" },
      ],
    };
    const progress = vi.spyOn(runner, "getSnapshot").mockReturnValue(snapshot);
    fireEvent.keyDown(screen.getByRole("button", { name: "Select First" }), { key: "Enter" });
    const bar = within(screen.getByRole("region", { name: "Canvas notifications" }));
    fireEvent.click(bar.getByText("Workflow failed"));
    expect(bar.getByText(error).closest("button")).toBeNull();
    progress.mockReturnValue({ ...snapshot, error: "Missing asset" });
    fireEvent.keyDown(screen.getByRole("button", { name: "Select Second" }), { key: "Enter" });
    expect(bar.getByText("Missing asset").closest("button")).toBe(
      bar.getByRole("button", { name: "Locate First" }),
    );
    unmount();
  });
  it("offers retrying incomplete steps through the existing Chat workflow runner", async () => {
    const { stream, unmount } = await serverBoard([
      { ...completedText("done"), title: "Completed step" },
      { ...completedText("failed"), title: "Failed step" },
    ]);
    const runner = stream.canvasWorkflow;
    vi.spyOn(runner, "getSnapshot").mockReturnValue({
      ...runner.getSnapshot(),
      error: "A branch failed. Completed outputs are retained.",
      completed: 1,
      total: 2,
      steps: [
        { node_id: "done", status: "completed" },
        { node_id: "failed", status: "failed", error_code: "permission_denied" },
      ],
    });
    const retry = vi.spyOn(runner, "retryIncomplete").mockResolvedValue(undefined);
    fireEvent.keyDown(screen.getByRole("button", { name: "Select Failed step" }), { key: "Enter" });
    fireEvent.click(await screen.findByRole("button", { name: "Retry incomplete steps" }));
    expect(retry).toHaveBeenCalledOnce();
    fireEvent.click(screen.getByText("Workflow failed"));
    const bar = within(screen.getByRole("region", { name: "Canvas notifications" }));
    expect(bar.getByText("Permission denied. Check the approval decision.")).toBeTruthy();
    expect(screen.queryByRole("button", { name: "Retry branch Completed step" })).toBeNull();
    fireEvent.click(screen.getByRole("button", { name: "Retry branch Failed step" }));
    expect(retry).toHaveBeenLastCalledWith("failed");
    expect(api.sendTurn).not.toHaveBeenCalled();
    unmount();
  });
  it("shows a saved image failure only under its step in workflow details", async () => {
    const error = "Output could not be verified. Check existing assets before resubmitting.";
    const { stream, unmount } = await serverBoard([
      {
        ...completedText("art"),
        title: "Banquet",
        modality: "image",
        status: "failed",
        error,
        versions: [{ id: "version-art", file_id: "image", prompt: "Scene", created_at: 1 }],
      },
      {
        id: "image",
        kind: "file",
        file: { ...file, type: "file" },
        provenance: { parent_id: "art" },
        x: 400,
        y: 0,
        width: 280,
        height: 240,
      },
    ]);
    const card = within(screen.getByRole("region", { name: "Canvas generation: Banquet" }));
    const toggle = card.getByRole("button", { name: "Expand generation controls" });
    expect(toggle.textContent).toBe("Version 1 of 1");
    expect(toggle.title).toBe("Expand generation controls");
    expect(toggle.getAttribute("aria-description")).toBeNull();
    expect(card.queryByText(error)).toBeNull();
    expect(card.getByRole("button", { name: "Review image versions" })).toBeTruthy();
    fireEvent.click(toggle);
    await screen.findByRole("dialog", { name: "Banquet" });
    expect(screen.queryByText(error)).toBeNull();
    fireEvent.click(toggle);
    const bar = within(screen.getByRole("region", { name: "Canvas notifications" }));
    fireEvent.click(bar.getByRole("button", { name: "Workflow failed" }));
    const row = bar.getByRole("button", { name: "Locate Banquet" });
    expect(screen.getByText(error).closest("button")).toBe(row);
    expect(bar.queryByRole("button", { name: /Retry/ })).toBeNull();
    fireEvent.click(row);
    expect(screen.queryByText(error)).toBeNull();
    expect(screen.getByRole("button", { name: "Select Banquet", pressed: true })).toBeTruthy();
    expect(stream.canvas.getSnapshot().dirty).toBe(false);
    expect(api.runCanvas).not.toHaveBeenCalled();
    expect(api.sendTurn).not.toHaveBeenCalled();
    unmount();
  });
  it("shows review and dependency blockers without retrying them", async () => {
    const { stream, unmount } = await serverBoard([
      { ...completedText("art"), title: "Cover" },
      { ...completedText("clip"), title: "Movie" },
    ]);
    const runner = stream.canvasWorkflow;
    vi.spyOn(runner, "getSnapshot").mockReturnValue({
      ...runner.getSnapshot(),
      remoteStatus: "failed",
      total: 2,
      steps: [
        { node_id: "art", status: "failed", error_code: "media_privacy", retry: "never" },
        { node_id: "clip", status: "failed", error_code: "dependency_blocked" },
      ],
    });
    fireEvent.keyDown(screen.getByRole("button", { name: "Select Cover" }), { key: "Enter" });
    const bar = within(await screen.findByRole("region", { name: "Canvas notifications" }));
    const cover = within(screen.getByRole("region", { name: "Canvas generation: Cover" }));
    expect(cover.getByText("Exact selected result")).toBeTruthy();
    expect(cover.getByText("Version 1 of 1")).toBeTruthy();
    expect(cover.queryByText("Review blocked")).toBeNull();
    expect(screen.queryByText(/Replace the rejected reference/)).toBeNull();
    fireEvent.click(await bar.findByText("Review blocked"));
    expect(bar.getByText(/Replace the rejected reference/)).toBeTruthy();
    expect(bar.getByText(/Blocked by an upstream/)).toBeTruthy();
    expect(bar.queryByRole("button", { name: /Retry/ })).toBeNull();
    expect(api.sendTurn).not.toHaveBeenCalled();
    unmount();
  });
  it("keeps empty cards clear and distinguishes review and upstream errors in workflow details", async () => {
    const card = (id: string, title: string, modality: "image" | "video") => ({
      ...completedText(id),
      title,
      modality,
      status: "failed" as const,
      active_version: undefined,
      versions: [],
    });
    const { stream, unmount } = await serverBoard(
      [card("art", "Cover", "image"), card("clip", "Movie", "video")],
      [{ id: "wire", source: "art", target: "clip" }],
    );
    const runner = stream.canvasWorkflow;
    const error = "Provider diagnostic";
    // Deliver the update through the workflow subscription, including to cards
    // whose selection and geometry do not change.
    vi.mocked(api.canvasRuns).mockResolvedValue({
      items: [
        {
          id: "review",
          session_id: "session",
          author: "owner",
          revision: "reviewed",
          updated_at: 1,
          value: {
            request: { request_id: "review", revision: "saved", node_ids: ["art", "clip"] },
            status: "failed",
            completed: 0,
            error,
            total: 2,
            steps: [
              { node_id: "art", status: "failed", error_code: "media_copyright", error },
              { node_id: "clip", status: "failed", error_code: "dependency_blocked" },
            ],
          },
        },
      ],
    });
    await act(() => runner.syncRemote());
    fireEvent.keyDown(screen.getByRole("button", { name: "Select Cover" }), { key: "Enter" });
    const cover = within(screen.getByRole("region", { name: "Canvas generation: Cover" }));
    const movie = within(screen.getByRole("region", { name: "Canvas generation: Movie" }));
    expect(cover.queryByRole("alert")).toBeNull();
    expect(movie.queryByRole("alert")).toBeNull();
    expect(screen.queryByText(/possible copyright|Blocked by an upstream/)).toBeNull();
    fireEvent.click(cover.getByRole("button", { name: "Collapse generation controls" }));
    expect(cover.queryByText("Review blocked")).toBeNull();
    expect(movie.queryByText("Blocked")).toBeNull();
    const bar = within(screen.getByRole("region", { name: "Canvas notifications" }));
    const toggle = bar.getByRole("button", { name: "Review blocked", expanded: false });
    expect(toggle.title).toBe("Workflow details");
    fireEvent.click(toggle);
    expect(bar.queryByText(error)).toBeNull();
    expect(
      bar.getByRole("button", { name: "Locate Cover", description: /possible copyright/ }),
    ).toBeTruthy();
    const locate = bar.getByRole("button", { name: "Locate Movie", description: /upstream step/ });
    fireEvent.click(within(locate).getByText(/Blocked by an upstream/));
    expect(toggle.getAttribute("aria-expanded")).toBe("false");
    expect(document.activeElement).toBe(
      screen.getByRole("application", { name: "Creative canvas" }),
    );
    expect(api.runCanvas).not.toHaveBeenCalled();
    expect(api.sendTurn).not.toHaveBeenCalled();
    unmount();
  });
  it("tidies dependencies from Canvas options in one undo step", async () => {
    mockCanvasSize();
    vi.mocked(api.listCanvas).mockResolvedValue({
      nodes: [
        {
          id: "board",
          updated_at: 1,
          meta: {
            ...emptyCanvas(),
            items: [
              {
                id: "brief",
                kind: "note",
                text: "# Original brief",
                x: 700,
                y: 100,
                width: 280,
                height: 220,
              },
              {
                id: "result",
                kind: "generation",
                modality: "text",
                prompt: "Original prompt",
                x: 0,
                y: 0,
                width: 360,
                height: 440,
                status: "completed",
                versions: [{ id: "v", text: "# Result", prompt: "Original prompt", created_at: 1 }],
              },
            ],
            edges: [{ id: "edge", source: "brief", target: "result" }],
          },
        },
      ],
    });
    const { stream, unmount } = setup();
    const user = userEvent.setup();
    await user.click(screen.getByRole("button", { name: "Canvas" }));
    await screen.findByRole("region", { name: "Canvas generation: text generation" });
    const before = JSON.stringify(stream.canvas.getSnapshot().document);
    await user.click(screen.getByRole("button", { name: "Canvas options" }));
    await user.click(screen.getByRole("button", { name: "Arrange canvas items" }));
    await waitFor(() => expect(stream.canvas.getSnapshot().dirty).toBe(true));
    const [brief, result] = stream.canvas.getSnapshot().document.items;
    expect(brief.x + brief.width).toBeLessThan(result.x);
    expect(result.kind === "generation" && result.status).toBe("completed");
    await user.click(screen.getByRole("button", { name: "Undo canvas change" }));
    expect(JSON.stringify(stream.canvas.getSnapshot().document)).toBe(before);
    expect(stream.canvas.getSnapshot().canUndo).toBe(false);
    unmount();
  });

  it("shows ordered reference thumbnails in the editor and preserves original input text", async () => {
    mockCanvasSize();
    const references: CanvasItem[] = Array.from({ length: 7 }, (_, index) => ({
      id: `reference-${index}`,
      kind: "note",
      title: `Scene ${index + 1}: ${"Long title ".repeat(16)}`,
      text: `# Original scene ${index + 1}\n\n**Keep Markdown input.**`,
      x: 400,
      y: index * 200,
      width: 280,
      height: 180,
    }));
    vi.mocked(api.listCanvas).mockResolvedValue({
      nodes: [
        {
          id: "board",
          updated_at: 1,
          meta: {
            ...emptyCanvas(),
            items: [
              ...references,
              {
                id: "image",
                kind: "generation",
                modality: "image",
                prompt: "Illustrate scenes",
                x: 0,
                y: 0,
                width: 360,
                height: 440,
              },
            ],
            edges: references.map((item) => ({
              id: `edge-${item.id}`,
              source: item.id,
              target: "image",
            })),
          },
        },
      ],
    });
    const { stream, unmount } = setup();
    fireEvent.click(screen.getByRole("button", { name: "Canvas" }));
    const card = await screen.findByRole("region", { name: "Canvas generation: image generation" });
    const open = () => {
      fireEvent.click(within(card).getByRole("button", { name: "Expand generation controls" }));
      return screen.getByRole("group", { name: "Creation references" });
    };
    const details = open();
    const links = within(details).getAllByRole("button", { name: /^Go to card:/ });
    expect(links.map((item) => item.getAttribute("aria-label"))).toEqual(
      references.map((item) => `Go to card: ${item.title?.trim()}`),
    );
    expect(links.every((item) => !item.hasAttribute("title"))).toBe(true);
    const area = screen.getByRole("application", { name: "Creative canvas" });
    const world = area.querySelector<HTMLElement>("[data-canvas-world]");
    const originalView = world?.style.transform;
    const reference = within(details).getAllByRole("button", { name: /^Go to card:/ })[0];
    const user = userEvent.setup();
    await user.click(reference);
    expect(
      screen.getByRole("button", { name: /^Select Scene 1:/ }).getAttribute("aria-pressed"),
    ).toBe("true");
    expect(world?.style.transform).toBe(originalView);
    const zoom = world?.dataset.zoom;
    fireEvent.wheel(area, { deltaX: 200, deltaY: 100 });
    const panned = world?.style.transform;
    expect(panned).not.toBe(originalView);
    expect(screen.queryByRole("group", { name: "Creation references" })).toBeNull();
    within(open())
      .getAllByRole("button", { name: /^Go to card:/ })[0]
      .focus();
    await user.keyboard("{Enter}");
    expect(world?.style.transform).not.toBe(panned);
    expect(world?.dataset.zoom).toBe(zoom);
    expect(document.activeElement).toBe(area);
    expect(stream.canvas.getSnapshot().document.items.slice(0, 7)).toEqual(references);
    expect(stream.canvas.getSnapshot().dirty).toBe(false);
    unmount();
  });

  it("navigates a hidden result reference to its owning card in a read-only shared canvas", async () => {
    mockCanvasSize();
    const items: CanvasItem[] = [
      {
        id: "original",
        kind: "generation",
        title: "Original result",
        modality: "text",
        prompt: "Draft",
        x: 5000,
        y: -2000,
        width: 360,
        height: 440,
        versions: [{ id: "v", file_id: "asset", prompt: "Draft", created_at: 1 }],
      },
      {
        id: "asset",
        kind: "file",
        x: 1000,
        y: 0,
        width: 280,
        height: 240,
        file: {
          ...file,
          type: "file",
          name: "Reference.pdf",
          path: "reference.pdf",
          mime: "application/pdf",
        },
      },
      {
        id: "next",
        kind: "generation",
        title: "Next step",
        modality: "text",
        prompt: "Continue",
        x: 0,
        y: 0,
        width: 360,
        height: 440,
      },
    ];
    vi.mocked(api.listCanvas).mockResolvedValue({
      role: "viewer",
      nodes: [
        {
          id: "board",
          updated_at: 1,
          meta: {
            ...emptyCanvas(),
            items,
            edges: [{ id: "edge", source: "asset", target: "next" }],
          },
        },
      ],
    });
    const { stream, unmount } = setup(false, true);
    const card = await screen.findByRole("region", { name: "Canvas generation: Next step" });
    expect(within(card).queryByRole("textbox")).toBeNull();
    fireEvent.keyDown(within(card).getByRole("button", { name: "Select Next step" }), {
      key: "Enter",
    });
    expect(screen.getByLabelText("Properties prompt")).toHaveProperty("disabled", true);
    const world = screen.getByRole("application").querySelector<HTMLElement>("[data-canvas-world]");
    const originalView = world?.style.transform;
    const before = JSON.stringify(stream.canvas.getSnapshot().document);
    const button = screen.getByRole("button", { name: "Locate Reference.pdf" });
    expect((button as HTMLButtonElement).disabled).toBe(false);
    fireEvent.click(button);
    expect(
      screen.getByRole("button", { name: "Select Original result" }).getAttribute("aria-pressed"),
    ).toBe("true");
    expect(screen.queryByRole("region", { name: "Canvas file: Reference.pdf" })).toBeNull();
    expect(world?.style.transform).toBe(originalView);
    expect(JSON.stringify(stream.canvas.getSnapshot().document)).toBe(before);
    expect(stream.canvas.getSnapshot().dirty).toBe(false);
    unmount();
  });

  it("renders generated Markdown in cards and version review while preserving its source", async () => {
    const source = [
      "# Chapter",
      "",
      "**Panel:** Sunrise with `warm light`.",
      "",
      "- First scene",
      "- Second scene",
      "",
      "| Scene | Mood |",
      "| --- | --- |",
      "| Meadow | Bright |",
      "",
      "```js",
      "const value = 1;",
      "```",
      "",
      "[Unsafe](javascript:alert(1))",
      "<script>alert(1)</script>",
    ].join("\n");
    vi.mocked(api.listCanvas).mockResolvedValue({
      nodes: [
        {
          id: "board",
          revision: "markdown",
          updated_at: 1,
          meta: {
            ...emptyCanvas(),
            items: [
              {
                id: "story",
                kind: "generation",
                modality: "text",
                prompt: "Write a story",
                status: "completed",
                x: 0,
                y: 0,
                width: 360,
                height: 440,
                versions: [
                  {
                    id: "previous",
                    text: "# Earlier\n\nA previous story.",
                    prompt: "Draft",
                    created_at: 1,
                  },
                  { id: "current", text: source, prompt: "Write a story", created_at: 2 },
                ],
                active_version: "current",
              },
              {
                id: "note",
                kind: "note",
                text: source,
                x: 400,
                y: 0,
                width: 280,
                height: 220,
              },
            ],
          },
        },
      ],
    });
    const user = userEvent.setup();
    const { stream, unmount } = setup();
    fireEvent.click(screen.getByRole("button", { name: "Canvas" }));
    const card = await screen.findByRole("region", { name: "Canvas generation: text generation" });
    expect(within(card).getByRole("heading", { level: 1, name: "Chapter" })).toBeTruthy();
    expect(card.querySelector("strong")?.textContent).toBe("Panel:");
    expect(within(card).getAllByRole("listitem")).toHaveLength(2);
    expect(within(card).getByRole("table")).toBeTruthy();
    expect(card.querySelector("pre code")?.textContent).toBe("const value = 1;");
    expect(card.querySelector('a[href^="javascript:"]')).toBeNull();
    expect(card.querySelector("script")).toBeNull();
    await user.click(within(card).getByRole("button", { name: "Review text versions" }));
    const review = await screen.findByRole("dialog", { name: "Compare versions" });
    expect(within(review).getByRole("heading", { level: 1, name: "Chapter" })).toBeTruthy();
    expect(within(review).getByRole("heading", { level: 1, name: "Earlier" })).toBeTruthy();
    const saved = stream.canvas.getSnapshot().document.items.find((item) => item.id === "story");
    expect(saved?.kind === "generation" && saved.versions?.[1].text).toBe(source);
    await user.click(within(review).getByRole("button", { name: "Close version review" }));
    const note = screen.getByRole("button", { name: "Preview Note" });
    expect(note.querySelector("strong")?.textContent).toBe("Panel:");
    expect(within(note).queryByRole("button")).toBeNull();
    await user.click(note);
    const viewer = screen.getByRole("dialog", { name: "Note" });
    expect(within(viewer).getByRole("heading", { name: "Chapter" })).toBeTruthy();
    expect(within(viewer).getByRole("table")).toBeTruthy();
    expect(viewer.querySelector("script, a, img, textarea")).toBeNull();
    await user.click(within(viewer).getByRole("button", { name: "Copy text" }));
    expect(await navigator.clipboard.readText()).toBe(source);
    await user.click(within(viewer).getByRole("button", { name: "Edit note" }));
    expect(
      (screen.getByRole("textbox", { name: "Edit canvas note" }) as HTMLTextAreaElement).value,
    ).toBe(source);
    const storedNote = stream.canvas
      .getSnapshot()
      .document.items.find((item) => item.id === "note");
    expect(storedNote?.kind === "note" && storedNote.text).toBe(source);
    unmount();
  });
  it("preserves named notes and generation steps returned by server operations", async () => {
    vi.mocked(api.listCanvas).mockResolvedValue({
      nodes: [
        {
          id: "board",
          revision: "named",
          updated_at: 1,
          meta: {
            ...emptyCanvas(),
            items: [
              {
                id: "scene",
                kind: "note",
                title: "Scene one",
                text: "A scene brief",
                x: 0,
                y: 0,
                width: 280,
                height: 180,
              },
              {
                id: "render",
                kind: "generation",
                title: "Video step",
                modality: "video",
                prompt: "Render the scene",
                x: 400,
                y: 0,
                width: 360,
                height: 440,
              },
            ],
          },
        },
      ],
    });
    const { stream, unmount } = setup();
    fireEvent.click(screen.getByRole("button", { name: "Canvas" }));
    expect(await screen.findByRole("button", { name: "Select Scene one" })).toBeTruthy();
    expect(screen.getByRole("button", { name: "Select Video step" })).toBeTruthy();
    expect(stream.canvas.getSnapshot().document.items.map((item) => item.title)).toEqual([
      "Scene one",
      "Video step",
    ]);
    unmount();
  });

  it("collapses completed controls while keeping results, edited prompts and the conversation draft", async () => {
    vi.mocked(api.listCanvas).mockResolvedValue({
      nodes: [
        {
          id: "board",
          revision: "saved",
          updated_at: 1,
          meta: {
            ...emptyCanvas(),
            items: [
              {
                id: "step",
                kind: "generation",
                modality: "text",
                prompt: "Original direction",
                status: "completed",
                versions: [
                  {
                    id: "version",
                    prompt: "Original direction",
                    text: "Retained result",
                    created_at: 1,
                  },
                ],
                active_version: "version",
                x: 0,
                y: 0,
                width: 360,
                height: 440,
              },
            ],
          },
        },
      ],
    });
    vi.mocked(api.saveCanvas).mockResolvedValue({ id: "board", revision: "saved" });
    const { stream, unmount } = setup();
    fireEvent.click(screen.getByRole("button", { name: "Canvas" }));
    const result = await screen.findByText("Retained result");
    const expand = screen.getByRole("button", { name: "Expand generation controls" });
    expect(expand.getAttribute("aria-expanded")).toBe("false");
    expect(screen.queryByRole("textbox", { name: "Generation node prompt" })).toBeNull();
    expect(screen.queryByRole("button", { name: "Generate text" })).toBeNull();
    expect(screen.getByRole("button", { name: "Review text versions" })).toBeTruthy();
    const header = screen.getByRole("button", { name: "Select text generation" });
    fireEvent.keyDown(header, { key: "Enter" });
    const user = userEvent.setup();
    await user.click(screen.getByRole("button", { name: "Review text versions" }));
    const comparison = await screen.findByRole("dialog", { name: "Version details" });
    expect(within(comparison).getAllByText("Retained result")).toHaveLength(1);
    expect(within(comparison).queryByRole("combobox")).toBeNull();
    expect(within(comparison).getByRole("button", { name: "Mark final" })).toBeTruthy();
    await user.click(within(comparison).getByRole("button", { name: "Close version review" }));
    expect(screen.queryByRole("dialog", { name: "Version details" })).toBeNull();
    expect(header.getAttribute("aria-pressed")).toBe("true");
    expect(screen.getByRole("button", { name: "Generate text" })).toBeTruthy();
    const prompt = screen.getByRole("textbox", { name: "Generation node prompt" });
    fireEvent.change(prompt, { target: { value: "Revised direction" } });
    fireEvent.click(screen.getByRole("button", { name: "Collapse generation controls" }));
    expect(screen.queryByRole("textbox", { name: "Generation node prompt" })).toBeNull();
    expect(screen.getByText("Retained result")).toBe(result);
    fireEvent.click(screen.getByRole("button", { name: "Expand generation controls" }));
    expect(screen.getByRole("textbox", { name: "Generation node prompt" })).toHaveProperty(
      "value",
      "Revised direction",
    );
    expect(stream.getSnapshot().draft).toBe("Existing draft");
    await act(() => stream.canvas.flush());
    unmount();
  });

  it("keeps errors out of empty cards and Stop available when controls are collapsed", async () => {
    vi.mocked(api.listCanvas).mockResolvedValue({
      nodes: [
        {
          id: "board",
          revision: "saved",
          updated_at: 1,
          meta: {
            ...emptyCanvas(),
            items: [
              {
                id: "step",
                kind: "generation",
                modality: "text",
                prompt: "A direction",
                status: "failed",
                error: "The model is unavailable. Try again.",
                x: 0,
                y: 0,
                width: 360,
                height: 440,
              },
            ],
          },
        },
      ],
    });
    const { stream, unmount } = setup();
    fireEvent.click(screen.getByRole("button", { name: "Canvas" }));
    const toggle = await screen.findByRole("button", { name: "Expand generation controls" });
    expect(toggle.textContent).toBe("Ready to create");
    expect(toggle.title).toBe("Expand generation controls");
    fireEvent.click(toggle);
    await screen.findByRole("textbox", { name: "Generation node prompt" });
    expect(screen.queryByText(/The model is unavailable/)).toBeNull();
    const runner = stream.canvasWorkflow;
    const running = { ...runner.getSnapshot(), running: true, current: "step", total: 1 };
    vi.spyOn(runner, "getSnapshot").mockReturnValue(running);
    const cancel = vi.spyOn(runner, "cancel").mockResolvedValue(undefined);
    fireEvent.click(screen.getByRole("button", { name: "Collapse generation controls" }));
    expect(screen.queryByRole("textbox", { name: "Generation node prompt" })).toBeNull();
    expect(screen.queryByText(/The model is unavailable/)).toBeNull();
    expect(toggle.title).not.toContain("The model is unavailable");
    fireEvent.click(screen.getByRole("button", { name: "Stop entire workflow" }));
    expect(cancel).toHaveBeenCalledOnce();
    unmount();
  });

  it("adjusts and restores the conversation split without replacing the draft or canvas", async () => {
    vi.mocked(api.listCanvas).mockResolvedValue({ nodes: [] });
    const { unmount } = setup();
    expect(screen.queryByRole("separator", { name: "Resize conversation and canvas" })).toBeNull();
    const draft = screen.getByLabelText("Draft");
    fireEvent.click(screen.getByRole("button", { name: "Canvas" }));
    const board = await screen.findByRole("form", { name: "Create with Morph" });
    const divider = screen.getByRole("separator", { name: "Resize conversation and canvas" });
    const width = Number(divider.getAttribute("aria-valuenow"));
    fireEvent.keyDown(divider, { key: "ArrowRight" });
    expect(localStorage.getItem("morph.panel-width.chat")).toBe(String(width + 16));
    expect(screen.getByLabelText("Draft")).toBe(draft);
    expect(draft.textContent).toBe("Existing draft");
    expect(screen.getByRole("form", { name: "Create with Morph" })).toBe(board);
    fireEvent.click(screen.getByRole("button", { name: "Canvas" }));
    expect(screen.queryByRole("separator", { name: "Resize conversation and canvas" })).toBeNull();
    fireEvent.click(screen.getByRole("button", { name: "Canvas" }));
    expect(
      screen
        .getByRole("separator", { name: "Resize conversation and canvas" })
        .getAttribute("aria-valuenow"),
    ).toBe(String(width + 16));
    expect(screen.getByRole("form", { name: "Create with Morph" })).toBe(board);
    unmount();
  });

  it("keeps workflow and sharing commands available in canvas options for compact layouts", async () => {
    vi.mocked(api.listCanvas).mockResolvedValue({
      nodes: [
        {
          id: "board",
          revision: "saved",
          updated_at: 1,
          meta: {
            ...emptyCanvas(),
            items: [
              {
                id: "step",
                kind: "generation",
                modality: "text",
                prompt: "Write a brief",
                x: 0,
                y: 0,
                width: 360,
                height: 440,
              },
            ],
          },
        },
      ],
    });
    const { unmount } = setup(true);
    fireEvent.click(screen.getByRole("button", { name: "Canvas" }));
    await screen.findByRole("button", { name: "Expand generation controls" });
    fireEvent.click(screen.getByRole("button", { name: "Canvas options" }));
    const options = await screen.findByRole("dialog", { name: "Canvas options" });
    const area = within(options).getByRole("combobox", { name: "Export area" });
    expect(area.tagName).toBe("BUTTON");
    await userEvent.click(area);
    expect(screen.getByRole("option", { name: "Selection" }).getAttribute("aria-disabled")).toBe(
      "true",
    );
    await userEvent.click(screen.getByRole("option", { name: "PDF page per frame" }));
    expect(within(options).getByRole("button", { name: "Export canvas as PNG" })).toHaveProperty(
      "disabled",
      true,
    );
    await userEvent.click(within(options).getByRole("combobox", { name: "Export resolution" }));
    await userEvent.keyboard("{Escape}");
    expect(screen.queryByRole("listbox")).toBeNull();
    expect(within(options).getByRole("button", { name: "Run all" })).toBeTruthy();
    expect(within(options).getByRole("button", { name: "Share and discuss canvas" })).toBeTruthy();
    unmount();
  });

  it("completes reference → generate → revise → compare → finalize → reload without flooding the board or changing the draft", async () => {
    vi.mocked(api.listCanvas).mockResolvedValue({ nodes: [] });
    vi.mocked(api.createCanvas).mockResolvedValue({ id: "board", revision: "saved" });
    vi.mocked(api.saveCanvas).mockResolvedValue({ id: "board", revision: "saved" });
    vi.mocked(api.fileContent).mockResolvedValue(new Blob(["image"], { type: "image/png" }));
    vi.spyOn(URL, "createObjectURL").mockReturnValue("blob:creative-result");
    vi.spyOn(URL, "revokeObjectURL").mockImplementation(() => {});
    vi.mocked(api.fileMeta).mockImplementation(async (_session, reference) =>
      reference.artifact
        ? {
            ...file,
            path: `${reference.artifact}.png`,
            name: `${reference.artifact}.png`,
            artifact: reference.artifact,
          }
        : { ...file, path: reference.path, name: reference.path },
    );
    const { stream, unmount } = setup();
    vi.spyOn(stream, "retain").mockReturnValue(() => {});
    let sequence = 0;
    const submit = vi.spyOn(stream, "submitCanvasPrompt").mockImplementation(async () => {
      const turn = `creative-${++sequence}`;
      const outputs = [1, 2].map((index) => ({
        id: `${turn}-output-${index}`,
        kind: "image",
        mime: "image/png",
        filename: "result.png",
        size_bytes: 10,
        url: "",
        turn_id: turn,
      }));
      vi.mocked(api.listArtifacts).mockResolvedValue({
        items: [...outputs].reverse(),
        offset: 0,
        limit: 50,
        has_more: false,
      });
      stream.receive({ id: 0, event: "turn_start", data: JSON.stringify({ turn_id: turn }) });
      setTimeout(() => {
        for (const output of outputs)
          stream.receive({ id: 0, event: "artifact", data: JSON.stringify(output) });
        stream.receive({
          id: 0,
          event: "final",
          data: JSON.stringify({ turn_id: turn, text: "Created the poster" }),
        });
        stream.receive({
          id: 0,
          event: "turn_end",
          data: JSON.stringify({ turn_id: turn, status: "completed" }),
        });
      }, 0);
      return turn;
    });
    fireEvent.click(screen.getByRole("button", { name: "Canvas" }));
    expect(await screen.findByRole("form", { name: "Create with Morph" })).toBeTruthy();
    fireEvent.click(screen.getByRole("button", { name: "Add reference.png to canvas" }));
    await screen.findByRole("region", { name: "Canvas file: reference.png" });
    fireEvent.click(screen.getByRole("button", { name: "Create from selection" }));
    await chooseCreationTool("Generate image");
    const creation = screen.getByRole("form", { name: "Create with Morph" });
    expect(within(creation).getByText("reference.png")).toBeTruthy();
    fireEvent.change(within(creation).getByLabelText("Creative direction"), {
      target: { value: "A warm studio poster" },
    });
    fireEvent.click(within(creation).getByRole("button", { name: "Generate" }));
    await waitFor(() => expect(stream.canvasWorkflow.getSnapshot().completed).toBe(1));
    let step = stream.canvas
      .getSnapshot()
      .document.items.find((item) => item.kind === "generation");
    if (step?.kind !== "generation") throw new Error("Missing creative step");
    expect(step.versions).toHaveLength(2);
    expect(submit.mock.calls[0][1]).toEqual([expect.objectContaining({ path: file.path })]);
    expect(
      screen.queryByRole("region", { name: "Canvas file: creative-1-output-1.png" }),
    ).toBeNull();
    expect(
      screen.queryByRole("region", { name: "Canvas file: creative-1-output-2.png" }),
    ).toBeNull();
    fireEvent.click(screen.getByRole("button", { name: "Expand generation controls" }));
    fireEvent.change(screen.getByLabelText("Generation node prompt"), {
      target: { value: "Keep the layout and use warmer light" },
    });
    fireEvent.click(screen.getByRole("button", { name: "Revise" }));
    await waitFor(() => expect(submit).toHaveBeenCalledTimes(2));
    await waitFor(() => expect(stream.canvasWorkflow.getSnapshot().running).toBe(false));
    step = stream.canvas.getSnapshot().document.items.find((item) => item.kind === "generation");
    if (step?.kind !== "generation") throw new Error("Missing revised step");
    expect(step.versions).toHaveLength(4);
    expect(submit.mock.calls[1][0]).toContain("Revise the selected previous result");
    expect(submit.mock.calls[1][1]).toContainEqual(
      expect.objectContaining({ path: "creative-1-output-2.png" }),
    );
    fireEvent.click(screen.getByRole("button", { name: "Review image versions" }));
    const review = await screen.findByRole("dialog", { name: "Compare versions" });
    await userEvent.click(within(review).getByRole("combobox", { name: "Left version" }));
    await userEvent.click(await screen.findByRole("option", { name: /^Version 1/ }));
    const left = within(review).getByRole("region", { name: "Left comparison" });
    expect(
      await within(review).findByRole("img", { name: "Left comparison: creative-1-output-1.png" }),
    ).toBeTruthy();
    fireEvent.click(within(left).getByRole("button", { name: "Use this version" }));
    fireEvent.click(within(left).getByRole("button", { name: "Mark final" }));
    await userEvent.keyboard("{Escape}");
    await waitFor(() =>
      expect(screen.queryByRole("dialog", { name: "Compare versions" })).toBeNull(),
    );
    fireEvent.click(screen.getByRole("button", { name: "Review image versions" }));
    const reopened = await screen.findByRole("dialog", { name: "Compare versions" });
    const rightVersion = within(reopened).getByRole("combobox", { name: "Right version" });
    const leftVersion = within(reopened).getByRole("combobox", { name: "Left version" });
    expect(rightVersion.textContent).toContain("Version 1 · Final · Current");
    expect(leftVersion.textContent).toContain("Version 4");
    await userEvent.click(within(reopened).getByRole("button", { name: "Swap versions" }));
    expect(leftVersion.textContent).toContain("Version 1");
    expect(rightVersion.textContent).toContain("Version 4");
    expect(await within(reopened).findAllByRole("img")).toHaveLength(2);
    await userEvent.keyboard("{Escape}");
    fireEvent.click(screen.getByRole("button", { name: "Final deliverables" }));
    const finals = await screen.findByRole("dialog", { name: "Final deliverables" });
    expect(within(finals).getByText("creative-1-output-1.png")).toBeTruthy();
    const useFinal = within(finals).getByRole("button", { name: "Use final in message" });
    expect(useFinal.querySelector(".lucide-message-circle-plus")).not.toBeNull();
    fireEvent.click(useFinal);
    expect(stream.getSnapshot().draft).toContain("Existing draft");
    expect(stream.getSnapshot().resources?.[0].resource.uri).toContain(
      `version=${encodeURIComponent(step.versions?.[0].id ?? "")}`,
    );
    expect(stream.getSnapshot().resources).toHaveLength(1);
    expect(stream.getSnapshot().resources?.[0].resource.file?.path).toBe("creative-1-output-1.png");
    await act(() => stream.canvas.flush());
    const saved = structuredClone(stream.canvas.getSnapshot().document);
    unmount();
    vi.mocked(api.listCanvas).mockResolvedValue({
      role: "owner",
      nodes: [{ id: "board", meta: saved, revision: "saved", updated_at: 1 }],
    });
    const reloaded = setup();
    await screen.findByRole("button", { name: "Review image versions" });
    const restored = reloaded.stream.canvas
      .getSnapshot()
      .document.items.find((item) => item.kind === "generation");
    expect(restored).toEqual(
      expect.objectContaining({
        final_version: step.versions?.[0].id,
        active_version: step.versions?.[0].id,
      }),
    );
    reloaded.unmount();
  });

  it("opens only on request, adds file actions to the board once and preserves the message draft", async () => {
    mockCanvasSize();
    vi.mocked(api.listCanvas).mockResolvedValue({ nodes: [] });
    const { stream, unmount } = setup();
    expect(api.listCanvas).not.toHaveBeenCalled();
    fireEvent.click(screen.getByRole("button", { name: "Add reference.png to canvas" }));
    await screen.findByRole("region", { name: "Canvas file: reference.png" });
    const area = screen.getByRole("application", { name: "Creative canvas" });
    const world = area.querySelector<HTMLElement>("[data-canvas-world]") as HTMLElement;
    expect(world.dataset.zoom).toBe("1");
    fireEvent.wheel(area, { deltaX: 15, deltaY: 20 });
    const camera = world.style.transform;
    fireEvent.click(screen.getByRole("button", { name: "Add reference.png to canvas" }));
    await waitFor(() => expect(stream.canvas.getSnapshot().document.items).toHaveLength(1));
    expect(world.style.transform).toBe(camera);
    fireEvent.click(screen.getByRole("button", { name: "Use in message" }));
    expect(stream.getSnapshot().resources?.[0].resource.file?.path).toBe(file.path);
    expect(stream.getSnapshot().draft).toBe("Existing draft");
    /* Save before unmount so the test leaves no asynchronous work behind. */
    vi.mocked(api.createCanvas).mockResolvedValue({ id: "board", revision: "revision" });
    await act(() => stream.canvas.flush());
    unmount();
  });

  it("collects each new artifact once across chat deltas when auto-collection is enabled", async () => {
    vi.mocked(api.listCanvas).mockResolvedValue({
      nodes: [
        { id: "board", updated_at: 1, meta: { ...emptyCanvas(), settings: { autoCollect: true } } },
      ],
    });
    vi.mocked(api.fileMeta).mockResolvedValue({ ...file, artifact: "new-output" });
    const { stream, unmount } = setup();
    fireEvent.click(screen.getByRole("button", { name: "Canvas" }));
    await waitFor(() => expect(stream.canvas.getSnapshot().ready).toBe(true));
    vi.mocked(api.fileMeta).mockClear();
    const output = {
      id: "new-output",
      turn_id: "turn",
      kind: "image",
      filename: file.name,
      mime: "image/png",
      size_bytes: 10,
      url: "",
    };
    await act(async () => {
      stream.receive({ id: 1, event: "artifact_ready", data: JSON.stringify(output) });
      stream.receive({
        id: 2,
        event: "thought",
        data: JSON.stringify({ turn_id: "turn", text: "More" }),
      });
      stream.receive({ id: 3, event: "artifact_ready", data: JSON.stringify(output) });
    });
    expect(api.fileMeta).toHaveBeenCalledTimes(1);
    expect(stream.canvas.getSnapshot().document.items).toMatchObject([
      { kind: "file", file: { artifact: "new-output" } },
    ]);
    unmount();
  });

  it("keeps ordinary chat artifacts off the board unless result collection is explicitly enabled", async () => {
    vi.mocked(api.listCanvas).mockResolvedValue({ nodes: [] });
    const { stream, unmount } = setup();
    fireEvent.click(screen.getByRole("button", { name: "Canvas" }));
    await screen.findByRole("form", { name: "Create with Morph" });
    await act(async () =>
      stream.receive({
        id: 0,
        event: "artifact_ready",
        data: JSON.stringify({
          turn_id: "turn",
          id: "ordinary-result",
          kind: "image",
          filename: "ordinary.png",
          mime: "image/png",
          size_bytes: 10,
          url: "",
        }),
      }),
    );
    expect(stream.canvas.getSnapshot().document.items).toHaveLength(0);
    unmount();
  });

  it("lets a shared viewer compare versions using exact-card reads without editing or finalizing", async () => {
    const document = {
      ...emptyCanvas(),
      items: [
        {
          id: "step",
          kind: "generation",
          modality: "image",
          prompt: "A poster",
          x: 0,
          y: 0,
          width: 360,
          height: 440,
          active_version: "first",
          versions: [
            { id: "first", file_id: "result", prompt: "Warm light", created_at: 1 },
            { id: "second", file_id: "alternate", prompt: "Cool light", created_at: 2 },
          ],
        },
        {
          id: "alternate",
          kind: "file",
          file: { ...file, path: "alternate.png", name: "alternate.png" },
          provenance: { parent_id: "step" },
          x: 700,
          y: 0,
          width: 280,
          height: 240,
        },
        {
          id: "result",
          kind: "file",
          file,
          provenance: { parent_id: "step" },
          x: 400,
          y: 0,
          width: 280,
          height: 240,
        },
      ],
    };
    vi.mocked(api.listCanvas).mockResolvedValue({
      role: "viewer",
      nodes: [{ id: "board", meta: document, revision: "saved", updated_at: 1 }],
    });
    vi.mocked(api.canvasFile).mockResolvedValue(new Blob(["image"], { type: "image/png" }));
    vi.mocked(api.fileMeta).mockClear();
    vi.mocked(api.fileContent).mockClear();
    vi.spyOn(URL, "createObjectURL").mockReturnValue("blob:shared-comparison");
    vi.spyOn(URL, "revokeObjectURL").mockImplementation(() => {});
    const { stream, unmount } = setup(false, true);
    fireEvent.keyDown(await screen.findByRole("button", { name: "Select image generation" }), {
      key: "Enter",
    });
    expect(screen.getByLabelText("Properties prompt")).toHaveProperty("disabled", true);
    fireEvent.click(await screen.findByRole("button", { name: "Review image versions" }));
    const review = await screen.findByRole("dialog", { name: "Compare versions" });
    expect(await within(review).findAllByRole("img", { name: /comparison:/ })).toHaveLength(2);
    for (const button of within(review).getAllByRole("button", { name: "Mark final" }))
      expect(button).toHaveProperty("disabled", true);
    expect(screen.queryByLabelText("Generation node prompt")).toBeNull();
    expect(api.fileMeta).not.toHaveBeenCalled();
    expect(api.fileContent).not.toHaveBeenCalled();
    expect(stream.canvas.getSnapshot().dirty).toBe(false);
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
    expect(stream.getSnapshot().draft).toContain("Existing draft");
    expect(stream.getSnapshot().resources?.[0].resource).toMatchObject({
      uri: "morph-canvas://session/brief",
      kind: "note",
      name: "Use soft lighting",
    });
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
    fireEvent.click(screen.getByRole("button", { name: "Choose a creation tool" }));
    fireEvent.click(screen.getByRole("button", { name: "Add text generation node" }));
    fireEvent.change(screen.getByLabelText("Generation node prompt"), {
      target: { value: "Write a warm creative brief" },
    });
    fireEvent.click(screen.getByRole("button", { name: "More selection actions" }));
    fireEvent.click(screen.getByRole("button", { name: "Group canvas selection" }));
    const duplicate = screen.getByRole("button", { name: "Duplicate selected canvas items" });
    expect(duplicate.textContent).toBe("Duplicate");
    fireEvent.click(duplicate);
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
    fireEvent.click(screen.getByRole("button", { name: "Choose a creation tool" }));
    fireEvent.click(screen.getByRole("button", { name: "Workflow templates" }));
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

  const html: ManagedFile = {
    ...file,
    root: "workspace",
    path: "cards/index.html",
    name: "index.html",
    mime: "text/html; charset=utf-8",
  };
  const pageSource = '<img src="front.jpg"><script>document.title = "Hello"</script>';

  it("adds pasted HTML as a file, isolates scripts until interaction and releases the preview", async () => {
    vi.mocked(api.listCanvas).mockResolvedValue({ nodes: [] });
    vi.mocked(api.listArtifacts).mockResolvedValue({
      items: [],
      offset: 0,
      limit: 50,
      has_more: false,
    });
    vi.mocked(api.listFileMessages).mockResolvedValue({ items: [], limit: 50, has_more: false });
    vi.mocked(api.createCanvas).mockResolvedValue({ id: "board", revision: "initial" });
    vi.mocked(api.saveCanvas).mockResolvedValue({ id: "board", revision: "saved" });
    vi.mocked(api.uploadFile).mockReset().mockResolvedValue(html);
    vi.mocked(api.fileMeta).mockResolvedValue(html);
    vi.mocked(api.fileContent)
      .mockReset()
      .mockImplementation(async (_session, ref) =>
        ref.path === html.path
          ? new Blob([pageSource], { type: html.mime })
          : new Blob(["image"], { type: "image/jpeg" }),
      );
    const { stream, unmount } = setup();
    fireEvent.click(screen.getByRole("button", { name: "Canvas" }));
    await waitFor(() => expect(stream.canvas.getSnapshot().ready).toBe(true));
    await userEvent.click(screen.getByRole("button", { name: "Add to canvas" }));
    await userEvent.click(screen.getByRole("button", { name: "HTML card" }));
    const picker = within(await screen.findByRole("dialog", { name: "HTML card" }));
    fireEvent.change(picker.getByLabelText("Paste HTML source"), { target: { value: pageSource } });
    fireEvent.click(picker.getByRole("button", { name: "Add to canvas" }));
    const frame = await screen.findByTitle("HTML preview of index.html");
    expect(vi.mocked(api.uploadFile).mock.calls[0][1].name).toBe("page.html");
    expect(await vi.mocked(api.uploadFile).mock.calls[0][1].text()).toBe(pageSource);
    expect(stream.canvas.getSnapshot().document.items).toMatchObject([
      { kind: "file", file: html, width: 640, height: 480 },
    ]);
    expect(frame.getAttribute("sandbox")).toBe("");
    expect(frame.getAttribute("srcdoc")).toContain('src="data:image/jpeg;base64,aW1hZ2U="');
    expect(api.fileContent).toHaveBeenCalledWith(
      "session",
      { root: "workspace", path: "cards/front.jpg" },
      true,
      expect.any(AbortSignal),
    );
    fireEvent.click(screen.getByRole("button", { name: "Interact" }));
    const active = screen.getByTitle("HTML preview of index.html");
    expect(active).not.toBe(frame);
    expect(active.getAttribute("sandbox")).toBe("allow-scripts");
    fireEvent.click(screen.getByRole("button", { name: "Stop interacting" }));
    const card = within(screen.getByRole("region", { name: "Canvas file: index.html" }));
    fireEvent.click(card.getByRole("button", { name: "Expand index.html" }));
    expect(
      within(screen.getByRole("dialog", { name: "index.html" }))
        .getByTitle("HTML preview of index.html")
        .getAttribute("sandbox"),
    ).toBe("allow-scripts");
    fireEvent.click(screen.getByRole("button", { name: "Close HTML card dialog" }));
    fireEvent.click(card.getByRole("button", { name: "Refresh" }));
    await waitFor(() => expect(api.fileContent).toHaveBeenCalledTimes(4));
    expect(stream.getSnapshot().draft).toBe("Existing draft");
    await act(() => stream.canvas.flush());
    const signal = vi.mocked(api.fileContent).mock.calls.at(-1)?.[3];
    unmount();
    expect(signal?.aborted).toBe(true);
  });

  it("keeps shared HTML source-only without resolving the owner's dependencies", async () => {
    vi.mocked(api.listCanvas).mockResolvedValue({
      role: "viewer",
      nodes: [
        {
          id: "board",
          revision: "saved",
          updated_at: 1,
          meta: {
            ...emptyCanvas(),
            items: [{ id: "html", kind: "file", file: html, x: 0, y: 0, width: 640, height: 480 }],
          },
        },
      ],
    });
    vi.mocked(api.canvasFile).mockResolvedValue(new Blob([pageSource], { type: html.mime }));
    vi.mocked(api.fileMeta).mockClear();
    vi.mocked(api.fileContent).mockClear();
    vi.spyOn(URL, "createObjectURL").mockReturnValue("blob:source");
    vi.spyOn(URL, "revokeObjectURL").mockImplementation(() => {});
    const { container } = setup(false, true);
    fireEvent.click(await screen.findByRole("button", { name: "Preview index.html" }));
    await waitFor(() => expect(container.querySelector("code")?.textContent).toBe(pageSource));
    expect(container.querySelector("iframe")).toBeNull();
    expect(api.fileContent).not.toHaveBeenCalled();
    expect(api.fileMeta).not.toHaveBeenCalled();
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
    const menu = within(screen.getByRole("dialog", { name: "Add to canvas" }));
    expect(menu.getAllByRole("button").map((button) => button.getAttribute("aria-label"))).toEqual([
      "Upload canvas files",
      "Session files",
      "HTML card",
      "Add note",
      "Add frame",
    ]);
    await userEvent.keyboard("{Escape}");
    expect(screen.queryByRole("dialog", { name: "Add to canvas" })).toBeNull();
    expect(document.activeElement).toBe(add);
  });

  it("separates AI creation, blank generation cards and workflows from Add", async () => {
    vi.mocked(api.listCanvas).mockResolvedValue({ nodes: [] });
    const { stream } = setup();
    fireEvent.click(screen.getByRole("button", { name: "Canvas" }));
    await waitFor(() => expect(stream.canvas.getSnapshot().ready).toBe(true));
    const trigger = screen.getByRole("button", { name: "Choose a creation tool" });
    await userEvent.click(trigger);
    const menu = within(screen.getByRole("dialog", { name: "Choose a creation tool" }));
    for (const type of ["image", "video", "audio", "text"]) {
      expect(menu.getByRole("button", { name: `Add ${type} generation node` })).toBeTruthy();
    }
    await userEvent.click(menu.getByRole("button", { name: "Workflow templates" }));
    await userEvent.click(menu.getByRole("button", { name: "Choose a creation tool" }));
    await userEvent.click(menu.getByRole("button", { name: "AI creation" }));
    await waitFor(() =>
      expect(document.activeElement).toBe(screen.getByLabelText("Creative direction")),
    );
    expect(stream.canvas.getSnapshot().document.items).toHaveLength(0);
  });

  it.each(["context menu", "wire", "quick actions"])(
    "opens Ask Agent from %s in the floating editor",
    async (entry) => {
      vi.mocked(api.saveCanvas).mockResolvedValue({ id: "board", revision: "updated" });
      const { stream, unmount } = await serverBoard([
        { ...completedText("source"), title: "Brief" },
      ]);
      const run = vi.spyOn(stream.canvasWorkflow, "run").mockResolvedValue();
      const header = screen.getByRole("button", { name: "Select Brief" });
      if (entry === "context menu") {
        fireEvent.contextMenu(header, { clientX: 200, clientY: 120 });
      } else {
        fireEvent.keyDown(header, { key: "Enter" });
        fireEvent.keyDown(screen.getByLabelText("Generation node prompt"), { key: "Escape" });
        if (entry === "wire") {
          const area = screen.getByRole("application", { name: "Creative canvas" });
          area.setPointerCapture = vi.fn();
          area.hasPointerCapture = vi.fn(() => false);
          const port = screen.getByRole("button", { name: /Connect from Brief/ });
          fireEvent.pointerDown(port, { button: 0, pointerId: 1 });
          const end = { clientX: 900, clientY: 160, pointerId: 1 };
          fireEvent.pointerMove(area, end);
          fireEvent.pointerUp(area, end);
        } else {
          fireEvent.click(screen.getByRole("button", { name: "Quick actions" }));
        }
      }
      fireEvent.click(
        screen.getByRole(entry === "quick actions" ? "button" : "menuitem", { name: "Ask Agent" }),
      );
      const editor = within(await screen.findByRole("dialog", { name: "Agent task" }));
      const prompt = editor.getByRole("textbox", { name: "Agent task instructions" });
      expect(document.activeElement).toBe(prompt);
      expect(editor.getByRole("button", { name: "Go to card: Brief" })).toBeTruthy();
      expect(editor.getByRole("button", { name: "Run task" })).toHaveProperty("disabled", true);
      fireEvent.change(prompt, { target: { value: "Split the script" } });
      fireEvent.keyDown(prompt, { key: "Escape" });
      expect(screen.queryByRole("dialog", { name: "Agent task" })).toBeNull();
      expect(screen.queryByRole("textbox", { name: "Agent task instructions" })).toBeNull();
      fireEvent.keyDown(screen.getByRole("button", { name: "Select Agent task" }), {
        key: "Enter",
      });
      expect(screen.getByRole("textbox", { name: "Agent task instructions" })).toHaveProperty(
        "value",
        "Split the script",
      );
      expect(run).not.toHaveBeenCalled();
      await act(() => stream.canvas.flush());
      unmount();
    },
  );

  it("opens the editor on the new variant and keeps the source file connected", async () => {
    vi.mocked(api.saveCanvas).mockResolvedValue({ id: "board", revision: "updated" });
    const { stream, unmount } = await serverBoard([
      completedText("first"),
      {
        kind: "file",
        file: { ...file, type: "file" },
        id: "asset",
        x: 400,
        y: 0,
        width: 280,
        height: 240,
      },
    ]);
    fireEvent.keyDown(screen.getByRole("button", { name: "Select reference.png" }), {
      key: "Enter",
    });
    fireEvent.click(screen.getByRole("button", { name: "Create variant step" }));
    const sheet = within(await screen.findByRole("dialog", { name: "image generation" }));
    expect(sheet.getByRole("button", { name: "Go to card: reference.png" })).toBeTruthy();
    expect(document.activeElement).toBe(sheet.getByLabelText("Generation node prompt"));
    expect(api.runCanvas).not.toHaveBeenCalled();
    await act(() => stream.canvas.flush());
    unmount();
  });

  it("keeps the Agent reply on the card and reruns from its floating editor", async () => {
    const { stream, unmount } = await serverBoard(
      [
        { ...completedText("source"), title: "Brief" },
        {
          ...completedText("agent"),
          title: "Story agent",
          prompt: "Split the script",
          settings: { operation: "agent" },
          x: 400,
        },
      ],
      [{ id: "brief-agent", source: "source", target: "agent", type: "text" }],
    );
    const run = vi.spyOn(stream.canvasWorkflow, "run").mockResolvedValue();
    const card = within(screen.getByRole("region", { name: "Canvas task: Story agent" }));
    const result = card.getByText("Exact selected result");
    fireEvent.pointerUp(result, { button: 0 });
    const editor = within(screen.getByRole("dialog", { name: "Story agent" }));
    const prompt = editor.getByRole("textbox", { name: "Agent task instructions" });
    expect(prompt).toHaveProperty("value", "Split the script");
    expect(card.queryByRole("textbox")).toBeNull();
    expect(card.queryByRole("button", { name: "Run again" })).toBeNull();
    expect(card.getByRole("button", { name: "Mark current version final" })).toBeTruthy();
    expect(editor.getByRole("button", { name: "About agent tasks" })).toBeTruthy();
    expect(editor.queryByRole("button", { name: "Generation settings" })).toBeNull();
    expect(editor.queryByRole("button", { name: "Revise" })).toBeNull();
    expect(editor.getByRole("button", { name: "Run again" })).toHaveProperty("disabled", false);
    fireEvent.keyDown(prompt, { key: "Enter", ctrlKey: true });
    expect(run).toHaveBeenCalledExactlyOnceWith(["agent"], undefined);
    expect(screen.queryByRole("dialog", { name: "Story agent" })).toBeNull();
    expect(card.getByText("Exact selected result")).toBe(result);
    unmount();
  });

  it("keeps drafts and inputs on the right card and sends only the active step to Chat", async () => {
    vi.mocked(api.saveCanvas).mockResolvedValue({ id: "board", revision: "updated" });
    const { stream, unmount } = await serverBoard([
      { ...completedText("source"), title: "Brief" },
      { ...completedText("target"), title: "Scene", x: 400 },
    ]);
    const run = vi.spyOn(stream.canvasWorkflow, "run").mockResolvedValue();
    function open(name: string) {
      const card = screen.getByRole("region", { name: `Canvas generation: ${name}` });
      fireEvent.click(within(card).getByRole("button", { name: "Expand generation controls" }));
      return within(screen.getByRole("dialog", { name }));
    }
    const scene = open("Scene");
    const prompt = scene.getByLabelText("Generation node prompt");
    fireEvent.change(prompt, { target: { value: "Open on a wide shot" } });
    fireEvent.click(scene.getByRole("button", { name: "Add workflow input" }));
    const choices = await screen.findByRole("dialog", { name: "Choose workflow input" });
    fireEvent.click(within(choices).getByText("Brief"));
    expect(scene.getByRole("button", { name: "Go to card: Brief" })).toBeTruthy();
    expect(stream.canvas.getSnapshot().document.edges).toMatchObject([
      { source: "source", target: "target" },
    ]);
    const source = open("Brief");
    expect(source.getByLabelText("Generation node prompt")).toHaveProperty(
      "value",
      "Create a scene",
    );
    expect(screen.queryByRole("dialog", { name: "Scene" })).toBeNull();
    const reopened = open("Scene");
    const edited = reopened.getByLabelText("Generation node prompt");
    expect(edited).toHaveProperty("value", "Open on a wide shot");
    fireEvent.click(reopened.getByRole("button", { name: "Remove reference Brief" }));
    expect(stream.canvas.getSnapshot().document.edges ?? []).toHaveLength(0);
    fireEvent.keyDown(edited, { key: "Enter" });
    fireEvent.keyDown(edited, { key: "Enter", ctrlKey: true, isComposing: true });
    expect(run).not.toHaveBeenCalled();
    fireEvent.keyDown(edited, { key: "Enter", ctrlKey: true });
    expect(run).toHaveBeenCalledExactlyOnceWith(["target"], undefined);
    expect(screen.queryByRole("dialog", { name: "Scene" })).toBeNull();
    const next = open("Brief");
    fireEvent.click(next.getByRole("button", { name: "Generate text" }));
    expect(run).toHaveBeenLastCalledWith(["source"], undefined);
    expect(run).toHaveBeenCalledTimes(2);
    await act(() => stream.canvas.flush());
    unmount();
  });

  it("creates one editable draft for mixed references and waits for explicit generation", async () => {
    vi.mocked(api.saveCanvas).mockResolvedValue({ id: "board", revision: "updated" });
    const { stream, unmount } = await serverBoard([
      { ...completedText("scene"), title: "Scene" },
      {
        kind: "note",
        id: "brief",
        title: "Brief",
        text: "Style",
        x: 420,
        y: 0,
        width: 280,
        height: 160,
      },
      {
        kind: "file",
        id: "photo",
        file: { ...file, type: "file" },
        x: 420,
        y: 220,
        width: 280,
        height: 180,
      },
    ]);
    const run = vi.spyOn(stream.canvasWorkflow, "run").mockResolvedValue();
    const area = screen.getByRole("application", { name: "Creative canvas" });
    fireEvent.keyDown(area, { key: "a", metaKey: true });
    fireEvent.click(screen.getByRole("button", { name: "Generate with references" }));
    const menu = within(await screen.findByRole("dialog", { name: "Generate with references" }));
    for (const name of ["Generate image", "Generate video", "Generate audio", "Create with Morph"])
      expect(menu.getByRole("button", { name })).toBeTruthy();
    fireEvent.click(menu.getByRole("button", { name: "Generate text" }));
    const prompt = await screen.findByLabelText("Generation node prompt");
    expect(document.activeElement).toBe(prompt);
    const doc = () => stream.canvas.getSnapshot().document;
    const sources = () => doc().edges?.map((edge) => edge.source);
    const draft = doc().items[3];
    expect(doc().items).toHaveLength(4);
    expect(draft).toMatchObject({ modality: "text", prompt: "", status: "idle", x: 764 });
    expect(sources()).toEqual(["scene", "brief", "photo"]);
    expect(doc().edges?.every((edge) => edge.target === draft.id)).toBe(true);
    const refs = within(screen.getByRole("group", { name: "Creation references" }));
    fireEvent.keyDown(refs.getByLabelText("Go to card: Brief"), { key: "ArrowLeft" });
    expect(sources()).toEqual(["brief", "scene", "photo"]);
    fireEvent.click(refs.getByLabelText("Reorder reference.png"));
    fireEvent.click(await screen.findByRole("button", { name: "Move earlier" }));
    expect(sources()).toEqual(["brief", "photo", "scene"]);
    fireEvent.click(refs.getByLabelText("Remove reference Scene"));
    expect(sources()).toEqual(["brief", "photo"]);
    expect(doc().items).toHaveLength(4);
    fireEvent.change(prompt, { target: { value: "Describe the scene" } });
    expect(run).not.toHaveBeenCalled();
    expect(api.sendTurn).not.toHaveBeenCalled();
    fireEvent.keyDown(prompt, { key: "Enter", ctrlKey: true });
    expect(run).toHaveBeenCalledExactlyOnceWith([draft.id], undefined);
    await act(() => stream.canvas.flush());
    expect(vi.mocked(api.saveCanvas).mock.calls.at(-1)?.[2].edges).toEqual(doc().edges);
    unmount();
  });

  it("keeps canvas shortcuts active when selecting empty generation steps together", async () => {
    const { stream, unmount } = await serverBoard(
      ["first", "second"].map((id, index) => ({
        kind: "generation",
        id,
        modality: "text",
        prompt: "",
        x: index * 400,
        y: 0,
        width: 360,
        height: 440,
      })),
    );
    const area = screen.getByRole("application", { name: "Creative canvas" });
    area.focus();
    fireEvent.keyDown(area, { key: "a", metaKey: true });
    expect(document.activeElement).toBe(area);
    expect(screen.getByText("2 selected")).toBeTruthy();
    fireEvent.keyDown(area, { key: "g", metaKey: true });
    expect(stream.canvas.getSnapshot().document.items.some((item) => item.kind === "frame")).toBe(
      true,
    );
    unmount();
  });

  it.each(["image", "video", "audio", "text"])(
    "creates a visible %s card, opens its unscaled prompt and keeps Properties explicit",
    async (type) => {
      mockCanvasSize();
      vi.stubGlobal(
        "ResizeObserver",
        class {
          constructor(private callback: ResizeObserverCallback) {}
          observe(target: Element) {
            if (target.getAttribute("role") === "application") {
              const contentRect = target.getBoundingClientRect();
              this.callback([{ target, contentRect } as ResizeObserverEntry], this);
            }
          }
          unobserve() {}
          disconnect() {}
        },
      );
      vi.mocked(api.runCanvas).mockClear();
      localStorage.setItem(
        "morph.canvas.view.session",
        JSON.stringify({ x: -4000, y: -3000, zoom: 0.4 }),
      );
      vi.mocked(api.listCanvas).mockResolvedValue({ nodes: [] });
      vi.mocked(api.createCanvas).mockResolvedValue({ id: "board", revision: "revision" });
      const { stream, unmount } = setup();
      fireEvent.click(screen.getByRole("button", { name: "Canvas" }));
      await waitFor(() => expect(stream.canvas.getSnapshot().ready).toBe(true));
      await userEvent.click(screen.getByRole("button", { name: "Choose a creation tool" }));
      await userEvent.click(screen.getByRole("button", { name: `Add ${type} generation node` }));
      const world = screen
        .getByRole("application")
        .querySelector<HTMLElement>("[data-canvas-world]");
      expect(world?.dataset.zoom).toBe("0.4");
      expect(world?.style.transform).not.toContain("-4000px");
      expect(stream.canvas.getSnapshot().document.items).toEqual([
        expect.objectContaining({ modality: type, prompt: "", status: "idle" }),
      ]);
      expect(api.runCanvas).not.toHaveBeenCalled();
      expect(screen.queryByRole("complementary", { name: "Canvas properties" })).toBeNull();
      const prompt = screen.getByLabelText("Generation node prompt");
      await waitFor(() => expect(document.activeElement).toBe(prompt));
      fireEvent.change(prompt, { target: { value: "A warm studio poster" } });
      expect(prompt.closest("[data-canvas-world]")).toBeNull();
      const sheet = prompt.closest<HTMLElement>("[data-generation-sheet]");
      if (!sheet) throw new Error("Missing sheet");
      expect(sheet.classList.contains("canvas-sheet")).toBe(true);
      expect(sheet.classList.contains("rounded-[22px]")).toBe(true);
      const { width, height } = sheet.style;
      expect(width).toBe("868px");
      expect(fireEvent.wheel(prompt, { deltaY: 20, cancelable: true })).toBe(true);
      expect(fireEvent.wheel(prompt, { ctrlKey: true, deltaY: 20, cancelable: true })).toBe(false);
      expect(Number(world?.dataset.zoom)).toBeLessThan(0.4);
      expect(sheet.style.width).toBe(width);
      expect(sheet.style.height).toBe(height);
      fireEvent.click(within(sheet).getByRole("button", { name: "Expand" }));
      expect(sheet.dataset.expanded).toBe("true");
      fireEvent.keyDown(prompt, { key: "Escape" });
      expect(sheet.dataset.expanded).toBe("false");
      fireEvent.keyDown(prompt, { key: "Escape" });
      expect(screen.queryByLabelText("Generation node prompt")).toBeNull();
      expect(document.activeElement).toBe(screen.getByRole("application"));
      fireEvent.click(screen.getByRole("button", { name: "Open item properties" }));
      expect(screen.getByLabelText("Properties prompt")).toHaveProperty(
        "value",
        "A warm studio poster",
      );
      fireEvent.click(screen.getByRole("button", { name: "Close properties" }));
      fireEvent.click(screen.getByRole("button", { name: "Generation settings" }));
      expect(screen.getByLabelText("Generation node prompt")).toHaveProperty(
        "value",
        "A warm studio poster",
      );
      const area = screen.getByRole("application");
      area.setPointerCapture = vi.fn();
      area.hasPointerCapture = vi.fn(() => false);
      fireEvent.pointerDown(area, { button: 0, pointerId: 2 });
      fireEvent.pointerUp(area, { button: 0, pointerId: 2 });
      expect(screen.queryByLabelText("Generation node prompt")).toBeNull();
      await act(() => stream.canvas.flush());
      unmount();
    },
  );

  it("right-drags a generated image without opening, selecting or editing it", async () => {
    const { stream, unmount } = await serverBoard([
      {
        ...completedText("poster"),
        title: "Poster",
        modality: "image",
        versions: [{ id: "version-poster", file_id: "asset", prompt: "Draft", created_at: 1 }],
      },
      {
        id: "asset",
        kind: "file",
        file: { ...file, type: "file" },
        provenance: { parent_id: "poster" },
        x: 400,
        y: 0,
        width: 280,
        height: 240,
      },
    ]);
    const area = screen.getByRole("application", { name: "Creative canvas" });
    area.setPointerCapture = vi.fn();
    area.hasPointerCapture = vi.fn(() => false);
    const card = within(screen.getByRole("region", { name: "Canvas generation: Poster" }));
    const world = area.querySelector<HTMLElement>("[data-canvas-world]");
    const before = world?.style.transform;
    const start = { button: 2, clientX: 210, clientY: 170 };
    fireEvent.pointerDown(card.getByText("Thumbnail"), start);
    fireEvent.contextMenu(area, start);
    fireEvent.pointerUp(area, { button: 2, clientX: 245, clientY: 205 });
    expect(world?.style.transform).not.toBe(before);
    expect(screen.queryByRole("menu")).toBeNull();
    expect(screen.queryByRole("dialog")).toBeNull();
    expect(card.getByRole("button", { name: "Select Poster", pressed: false })).toBeTruthy();
    expect(stream.canvas.getSnapshot().dirty).toBe(false);
    expect(api.runCanvas).not.toHaveBeenCalled();
    fireEvent.click(card.getByRole("button", { name: "Generation settings" }));
    expect(screen.getByRole("dialog", { name: "Poster" })).toBeTruthy();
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
