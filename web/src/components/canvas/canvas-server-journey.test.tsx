import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { act, fireEvent, render, screen, waitFor, within } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { FileActions } from "@/components/files/file-actions";
import { api } from "@/lib/api";
import { type CanvasDocument, type CanvasItem, emptyCanvas } from "@/lib/canvas";
import type { CanvasResource, CanvasRunState } from "@/lib/canvas-resources";
import type { ManagedFile } from "@/lib/files";
import { SessionStreamContext } from "@/lib/session-stream-context";
import { SessionStreams } from "@/lib/session-streams";
import { CanvasButton, CanvasWorkspace } from "./canvas-workspace";

vi.mock("@/lib/api", () => ({
  api: {
    listCanvas: vi.fn(),
    createCanvas: vi.fn(),
    saveCanvas: vi.fn(),
    canvasModels: vi.fn(),
    canvasRuns: vi.fn(),
    canvasRun: vi.fn(),
    runCanvas: vi.fn(),
    cancelCanvasRun: vi.fn(),
    fileMeta: vi.fn(),
    fileMediaInfo: vi.fn(),
    fileContent: vi.fn(),
    canvasFile: vi.fn(),
    listFiles: vi.fn(),
    listFileMessages: vi.fn(),
    listArtifacts: vi.fn(),
    sendTurn: vi.fn(),
  },
  errorMessage: (error: Error) => error.message,
  isApiError: (error: { status?: number }) => typeof error.status === "number",
}));
vi.mock("@/components/files/file-thumbnail", () => ({
  FileThumbnail: () => <span>Thumbnail</span>,
}));

type Generation = Extract<CanvasItem, { kind: "generation" }>;
const reference: ManagedFile = {
  root: "output",
  path: "reference.png",
  name: "reference.png",
  type: "file",
  mime: "image/png",
  size_bytes: 10,
  modified_at: 1,
};
const mime = { text: "text/markdown", image: "image/png", video: "video/mp4", audio: "audio/wav" };
const extension = { text: "md", image: "png", video: "mp4", audio: "wav" };
const sessions: SessionStreams[] = [];

function configured(model: string) {
  return {
    key: "",
    model,
    provider: "test",
    adapter: "test",
    seed: false,
    configured: true,
    estimated_cost: null,
    estimated_credits: null,
  };
}

beforeEach(() => {
  vi.clearAllMocks();
  vi.stubGlobal("matchMedia", () => ({ matches: true }));
  vi.stubGlobal("fetch", vi.fn().mockRejectedValue(new Error("Unexpected network request")));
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
  vi.spyOn(URL, "createObjectURL").mockReturnValue("blob:server-result");
  vi.spyOn(URL, "revokeObjectURL").mockImplementation(() => {});
  vi.mocked(api.canvasModels).mockResolvedValue({
    model_catalog: {
      text: [configured("text")],
      image: [configured("image")],
      video: [configured("video")],
      audio: [configured("audio")],
    },
    media: [],
  });
  vi.mocked(api.fileContent).mockResolvedValue(new Blob(["result"]));
  vi.mocked(api.canvasFile).mockResolvedValue(new Blob(["result"]));
});
afterEach(() => {
  for (const streams of sessions.splice(0)) streams.dispose();
  localStorage.clear();
  vi.restoreAllMocks();
  vi.unstubAllGlobals();
});

function mount(sessionId: string) {
  const streams = new SessionStreams(vi.fn());
  sessions.push(streams);
  const stream = streams.get(sessionId);
  stream.setDraft("**Existing Chat draft**\n\nDo not send this yet.");
  stream.attach(reference);
  vi.spyOn(stream, "retain").mockReturnValue(() => {});
  vi.spyOn(stream as unknown as { connect: () => Promise<void> }, "connect").mockResolvedValue();
  const legacy = vi.spyOn(stream, "submitCanvasPrompt");
  const client = new QueryClient({ defaultOptions: { queries: { retry: false } } });
  const view = render(
    <QueryClientProvider client={client}>
      <SessionStreamContext value={streams}>
        <CanvasWorkspace sessionId={sessionId}>
          <CanvasButton />
          <FileActions file={reference} />
        </CanvasWorkspace>
      </SessionStreamContext>
    </QueryClientProvider>,
  );
  return { ...view, stream, legacy, client };
}

function generation(document: CanvasDocument): Generation {
  const node = document.items.find((item) => item.kind === "generation");
  if (node?.kind !== "generation") throw new Error("Missing server generation node");
  return node;
}

describe("current Chat-owned Canvas server journey", () => {
  async function chooseCreationTool(label: string) {
    fireEvent.click(screen.getByRole("button", { name: "Generation settings" }));
    const menu = await screen.findByRole("dialog", { name: "Generation settings" });
    fireEvent.click(within(menu).getByRole("button", { name: label }));
  }
  it("keeps session references and the draft visible when a new model cannot accept them", async () => {
    const controls = {
      sizes: [{ value: "720p", label: "720p" }],
      default_size: "720p",
      ratios: ["16:9", "9:16"],
      durations: [5, 10],
      duration_mode: "exact" as const,
      default_duration: 5,
      min_duration: 5,
      max_duration: 10,
      max_reference_images: 1,
      max_reference_videos: 2,
      max_total_references: 3,
    };
    const model = {
      key: "",
      model: "video",
      provider: "test",
      adapter: "test-video",
      seed: false,
      configured: true,
      estimated_cost: null,
      estimated_credits: null,
      controls,
    };
    vi.mocked(api.canvasModels).mockResolvedValue({
      model_catalog: {
        image: [],
        text: [],
        audio: [],
        video: [
          model,
          { ...model, key: "clip-only", controls: { ...controls, max_reference_images: 0 } },
        ],
      },
      media: [],
    });
    vi.mocked(api.listCanvas).mockResolvedValue({ workflow_api: true, role: "owner", nodes: [] });
    vi.mocked(api.createCanvas).mockResolvedValue({ id: "board", revision: "initial" });
    vi.mocked(api.saveCanvas).mockResolvedValue({ id: "board", revision: "saved" });
    vi.mocked(api.canvasRuns).mockResolvedValue({ items: [] });
    vi.mocked(api.fileMediaInfo).mockResolvedValue({ width: 160, height: 90 });
    vi.mocked(api.fileMeta).mockResolvedValue(reference);
    vi.mocked(api.listArtifacts).mockResolvedValue({
      items: [],
      offset: 0,
      limit: 50,
      has_more: false,
    });
    vi.mocked(api.listFileMessages).mockResolvedValue({ items: [], limit: 50, has_more: false });
    const { stream } = mount("session-references");
    const user = userEvent.setup();
    await user.click(screen.getByRole("button", { name: "Canvas" }));
    await screen.findByRole("form", { name: "Create with Morph" });
    await chooseCreationTool("Generate video");
    const form = within(screen.getByRole("form", { name: "Create with Morph" }));
    async function choose(name: string, label: string) {
      await user.click(form.getByRole("combobox", { name }));
      await user.click(await screen.findByRole("option", { name: label }));
    }

    await form.findByText("720p · 5s");
    const prompt = form.getByLabelText<HTMLTextAreaElement>("Creative direction");
    fireEvent.change(prompt, { target: { value: "Pan left" } });
    const settings = form.getByRole("button", { name: "Creative settings" });
    await user.click(settings);
    await choose("Generation duration", "10 seconds");
    await user.click(settings);
    await user.click(form.getByRole("button", { name: "Add references" }));
    await user.click(screen.getByRole("button", { name: "Session files" }));
    const files = within(await screen.findByRole("region", { name: "Canvas session files" }));
    const add = await files.findByRole("button", { name: "Add reference.png to canvas" });
    await user.click(add);
    await user.click(add);
    await user.click(files.getByRole("button", { name: "Close session files" }));
    expect(await form.findByText("720p · 10s")).toBeTruthy();
    expect(form.getByText("Image 1/1")).toBeTruthy();
    expect(stream.canvas.getSnapshot().document.items).toHaveLength(1);
    await user.click(settings);
    await choose("Generation model", "clip-only");
    await user.click(settings);
    expect(form.getByText("720p · 10s · clip-only")).toBeTruthy();
    expect(form.getByRole("alert").textContent).toContain("Remove 1 image reference");
    const generate = form.getByRole<HTMLButtonElement>("button", { name: "Generate" });
    expect(generate.disabled).toBe(true);
    fireEvent.keyDown(prompt, { key: "Enter", ctrlKey: true });
    expect(api.runCanvas).not.toHaveBeenCalled();
    await user.click(form.getByRole("button", { name: "Remove reference reference.png" }));
    expect(form.queryByRole("alert")).toBeNull();
    expect(generate.disabled).toBe(false);
    expect(prompt.value).toBe("Pan left");
    expect(stream.canvas.getSnapshot().document.items).toHaveLength(1);
    await act(() => stream.canvas.flush());
  });

  it.each(["text", "image", "video", "audio"] as const)(
    "%s: references → server run → exact revision → compare/current/final → reload",
    async (modality) => {
      const sessionId = `server-journey-${modality}`;
      let document: CanvasDocument = { ...emptyCanvas(), settings: { autoCollect: true } };
      let revision = 1;
      let sequence = 0;
      let run: CanvasResource<CanvasRunState> | undefined;
      vi.mocked(api.listCanvas).mockImplementation(async () => ({
        workflow_api: true,
        role: "owner",
        nodes: revision
          ? [
              {
                id: "board",
                revision: `revision-${revision}`,
                updated_at: revision,
                meta: structuredClone(document),
              },
            ]
          : [],
      }));
      const save = async (next: CanvasDocument) => {
        document = structuredClone(next);
        return { id: "board", revision: `revision-${++revision}` };
      };
      vi.mocked(api.createCanvas).mockImplementation(async (_session, next) => save(next));
      vi.mocked(api.saveCanvas).mockImplementation(async (_session, _board, next, expected) => {
        expect(expected).toBe(`revision-${revision}`);
        return save(next);
      });
      vi.mocked(api.canvasRun).mockImplementation(async (_session, id) => {
        if (!run || run.id !== id) throw new Error("Unknown workflow");
        return structuredClone(run);
      });
      vi.mocked(api.canvasRuns).mockImplementation(async () => ({
        items: run ? [structuredClone(run)] : [],
      }));
      vi.mocked(api.fileMeta).mockImplementation(async (_session, requested) => {
        const item = document.items.find(
          (item) =>
            item.kind === "file" &&
            (requested.artifact
              ? item.file.artifact === requested.artifact
              : item.file.path === requested.path),
        );
        return item?.kind === "file" ? item.file : reference;
      });
      vi.mocked(api.runCanvas).mockImplementation(async (_session, request) => {
        expect(request.revision).toBe(`revision-${revision}`);
        const node = generation(document);
        expect(request.node_ids).toEqual([node.id]);
        expect(node.modality).toBe(modality);
        const source = document.items.find(
          (item) => item.kind === "file" && item.file.path === reference.path,
        );
        expect(document.edges).toContainEqual(
          expect.objectContaining({ source: source?.id, target: node.id }),
        );
        run = {
          id: request.request_id,
          session_id: sessionId,
          author: "owner",
          revision: `run-${++sequence}`,
          updated_at: sequence,
          value: {
            turn_id: `chat-${modality}-${sequence}`,
            status: "running",
            completed: 0,
            total: 1,
            request,
            steps: [
              {
                node_id: node.id,
                status: "running",
                agent_id: "/root/creative",
                turn_id: `child-${modality}-${sequence}`,
              },
            ],
          },
        };
        return structuredClone(run);
      });
      const view = mount(sessionId);
      const { stream, legacy } = view;
      const original = stream.getSnapshot();
      const finish = async () => {
        if (!run) throw new Error("No accepted server run");
        const node = generation(document);
        const id = `version-${modality}-${sequence}`;
        const fileId = `output-${modality}-${sequence}`;
        const name = `${fileId}.${extension[modality]}`;
        const child = `child-${modality}-${sequence}`;
        const result =
          modality === "text"
            ? { text: `# Server result ${sequence}\n\n**Raw Markdown**` }
            : { file_id: fileId };
        const next = {
          ...node,
          status: "completed" as const,
          active_version: id,
          output_text: modality === "text" ? result.text : "",
          output_ids: modality === "text" ? [] : [fileId],
          versions: [
            ...(node.versions ?? []),
            {
              id,
              ...result,
              prompt: node.prompt,
              created_at: sequence,
              turn_id: child,
              settings: node.settings,
            },
          ],
        };
        document = {
          ...document,
          items: document.items.map((item) => (item.id === node.id ? next : item)),
        };
        if (modality !== "text")
          document.items.push({
            id: fileId,
            kind: "file",
            x: 0,
            y: 0,
            width: 280,
            height: 240,
            file: {
              ...reference,
              type: "file",
              path: name,
              name,
              artifact: fileId,
              mime: mime[modality],
              modified_at: sequence,
            },
          });
        revision++;
        run = {
          ...run,
          value: {
            ...run.value,
            status: "completed",
            completed: 1,
            steps: run.value.steps.map((step) => ({ ...step, status: "completed" })),
          },
        };
        await act(async () => {
          if (modality !== "text")
            stream.receive({
              id: 0,
              event: "artifact",
              data: JSON.stringify({
                id: fileId,
                kind: modality,
                mime: mime[modality],
                filename: name,
                size_bytes: 10,
                url: "",
                turn_id: child,
              }),
            });
          stream.receive({
            id: 0,
            event: "final",
            data: JSON.stringify({
              turn_id: run?.value.turn_id,
              text: "The requested Canvas result is ready.",
            }),
          });
          stream.receive({
            id: 0,
            event: "turn_end",
            data: JSON.stringify({
              turn_id: run?.value.turn_id,
              status: "completed",
            }),
          });
          await stream.canvasWorkflow.syncRemote();
        });
        await waitFor(() => expect(stream.canvasWorkflow.getSnapshot().running).toBe(false));
        expect(generation(stream.canvas.getSnapshot().document).active_version).toBe(id);
        expect(stream.getSnapshot().state.turnId).toBeNull();
        expect(stream.getSnapshot().draft).toBe(original.draft);
        expect(stream.getSnapshot().files).toEqual(original.files);
        expect(screen.queryByRole("region", { name: `Canvas file: ${name}` })).toBeNull();
        return id;
      };

      fireEvent.click(screen.getByRole("button", { name: "Canvas" }));
      await screen.findByRole("form", { name: "Create with Morph" });
      expect(stream.canvas.getSnapshot().serverRuns).toBe(true);
      expect(stream.canvas.getSnapshot().document.settings?.autoCollect).toBe(true);
      fireEvent.click(screen.getByRole("button", { name: "Add reference.png to canvas" }));
      await screen.findByRole("region", { name: "Canvas file: reference.png" });
      fireEvent.click(screen.getByRole("button", { name: "Create from selection" }));
      await chooseCreationTool(`Generate ${modality}`);
      const creation = screen.getByRole("form", { name: "Create with Morph" });
      expect(
        within(creation).getByRole("group", { name: "Selected creation references" }).textContent,
      ).toContain(reference.name);
      fireEvent.change(within(creation).getByLabelText("Creative direction"), {
        target: { value: "Create a warm forest scene" },
      });
      fireEvent.click(within(creation).getByRole("button", { name: "Generate" }));
      await waitFor(() => expect(api.runCanvas).toHaveBeenCalledTimes(1));
      await waitFor(() => expect(stream.getSnapshot().state.turnId).toBe(`chat-${modality}-1`));
      expect(generation(stream.canvas.getSnapshot().document).versions ?? []).toHaveLength(0);
      expect(legacy).not.toHaveBeenCalled();
      const first = await finish();
      fireEvent.click(screen.getByRole("button", { name: "Expand generation controls" }));
      fireEvent.change(screen.getByLabelText("Generation node prompt"), {
        target: { value: "Keep the layout and add warmer light" },
      });
      fireEvent.click(screen.getByRole("button", { name: "Revise" }));
      await waitFor(() => expect(api.runCanvas).toHaveBeenCalledTimes(2));
      const node = generation(stream.canvas.getSnapshot().document);
      expect(vi.mocked(api.runCanvas).mock.calls[1][1]).toEqual(
        expect.objectContaining({
          revision_node: node.id,
          revision_version: first,
          node_ids: [node.id],
        }),
      );
      await waitFor(() => expect(stream.getSnapshot().state.turnId).toBe(`chat-${modality}-2`));
      await finish();
      fireEvent.click(screen.getByRole("button", { name: `Review ${modality} versions` }));
      const review = await screen.findByRole("dialog", { name: "Compare versions" });
      expect(within(review).getByLabelText("Left version").textContent).toContain("Version 1");
      expect(within(review).getByLabelText("Right version").textContent).toContain("Version 2");
      const left = within(review).getByRole("region", { name: "Left comparison" });
      fireEvent.click(within(left).getByRole("button", { name: "Use this version" }));
      fireEvent.click(within(left).getByRole("button", { name: "Mark final" }));
      await userEvent.keyboard("{Escape}");
      await act(() => stream.canvas.flush());
      expect(generation(document)).toMatchObject({ active_version: first, final_version: first });
      expect(generation(document).versions).toHaveLength(2);
      expect(legacy).not.toHaveBeenCalled();
      expect(api.sendTurn).not.toHaveBeenCalled();
      expect(fetch).not.toHaveBeenCalled();
      expect(api.canvasRuns).toHaveBeenCalled();
      view.unmount();
      view.client.clear();

      const reload = mount(sessionId);
      await screen.findByRole("region", { name: `Canvas generation: ${modality} generation` });
      await waitFor(() =>
        expect(generation(reload.stream.canvas.getSnapshot().document)).toMatchObject({
          active_version: first,
          final_version: first,
        }),
      );
      expect(generation(reload.stream.canvas.getSnapshot().document).versions).toHaveLength(2);
      expect(screen.getAllByRole("region", { name: /^Canvas file:/ })).toHaveLength(1);
      expect(reload.stream.getSnapshot().draft).toBe(original.draft);
      expect(api.runCanvas).toHaveBeenCalledTimes(2);
      reload.unmount();
      reload.client.clear();
    },
  );
});

it.each([
  { available: true, wire: false },
  { available: false, wire: false },
  { available: true, wire: true },
  { available: false, wire: true },
])(
  "checks depth availability ($available) before submitting a selected video and range (wire=$wire)",
  async ({ available, wire }) => {
    vi.mocked(api.canvasModels).mockResolvedValue({
      video_depth_available: available,
      model_catalog: { text: [], image: [], video: [], audio: [] },
      media: [],
    });
    const video = {
      ...reference,
      type: "file" as const,
      name: "walk.mp4",
      path: "walk.mp4",
      mime: "video/mp4",
    };
    const document: CanvasDocument = {
      ...emptyCanvas(),
      items: [{ id: "source", kind: "file", file: video, x: 0, y: 0, width: 300, height: 250 }],
    };
    vi.mocked(api.listCanvas).mockResolvedValue({
      workflow_api: true,
      role: "owner",
      nodes: [{ id: "board", revision: "r", updated_at: 1, meta: document }],
    });
    vi.mocked(api.canvasRuns).mockResolvedValue({ items: [] });
    vi.mocked(api.saveCanvas).mockResolvedValue({ id: "board", revision: "r2" });
    const { stream, legacy } = mount("depth");
    const run = vi.spyOn(stream.canvasWorkflow, "run").mockResolvedValue();
    fireEvent.click(screen.getByRole("button", { name: "Canvas" }));
    fireEvent.keyDown(await screen.findByRole("button", { name: "Select walk.mp4" }), {
      key: "Enter",
    });
    if (wire) {
      const area = screen.getByRole("application", { name: "Creative canvas" });
      area.setPointerCapture = vi.fn();
      area.hasPointerCapture = vi.fn(() => false);
      const [x, y, zoom] =
        (area.querySelector("[data-canvas-world]") as HTMLElement).style.transform
          .match(/-?[\d.]+/g)
          ?.map(Number) ?? [];
      const port = screen.getByRole("button", { name: /Connect from walk.mp4/ });
      const draw = () => {
        fireEvent.pointerDown(port, { button: 0, pointerId: 1 });
        const end = { clientX: x + 480 * zoom, clientY: y + 90 * zoom, pointerId: 1 };
        fireEvent.pointerMove(area, end);
        fireEvent.pointerUp(area, end);
        fireEvent.click(screen.getByRole("menuitem", { name: "Extract video depth" }));
      };
      draw();
      await screen.findByRole("dialog", { name: "Video depth" });
      fireEvent.keyDown(window.document.body, { key: "Escape" });
      await waitFor(() => expect(screen.queryByRole("dialog", { name: "Video depth" })).toBeNull());
      expect(stream.canvas.getSnapshot().document.items).toHaveLength(1);
      expect(run).not.toHaveBeenCalled();
      draw();
    } else fireEvent.click(await screen.findByRole("button", { name: "Extract video depth" }));
    if (!available) {
      await screen.findByText(/Install or enable vid_depth/);
      expect(screen.getByRole("button", { name: "Extract depth" }).hasAttribute("disabled")).toBe(
        true,
      );
      expect(run).not.toHaveBeenCalled();
      expect(stream.canvas.getSnapshot().document.items).toHaveLength(1);
      return;
    }
    await userEvent.click(await screen.findByRole("button", { name: "480p" }));
    fireEvent.change(screen.getByLabelText("Start (s)"), { target: { value: "1.5" } });
    fireEvent.change(screen.getByLabelText("Duration (s)"), { target: { value: "6" } });
    fireEvent.click(screen.getByRole("button", { name: "Extract depth" }));
    const board = stream.canvas.getSnapshot().document;
    const depth = generation(board);
    if (wire) expect(depth).toMatchObject({ x: 480, y: 90 });
    expect(depth.settings).toEqual({
      operation: "depth",
      size: "480p",
      start_time: 1.5,
      duration: 6,
    });
    expect(board.edges).toContainEqual(
      expect.objectContaining({ source: "source", target: depth.id, type: "video" }),
    );
    expect(run).toHaveBeenCalledWith([depth.id]);
    expect(legacy).not.toHaveBeenCalled();
    expect(stream.getSnapshot().draft).toContain("Existing Chat draft");
  },
);
