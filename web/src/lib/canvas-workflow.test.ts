import { createHash } from "node:crypto";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { api } from "./api";
import { type CanvasDocument, type CanvasItem, emptyCanvas } from "./canvas";
import { type CanvasGeneration, chooseVersion, recordVersions } from "./canvas-creative";
import { createTask, taskInputs } from "./canvas-tasks";
import { workflowFingerprint } from "./canvas-workflow";
import type { ManagedFile } from "./files";
import { messageResources } from "./input-resources";
import { fileMessageDisplay } from "./message-files";
import { SessionStream } from "./session-streams";

vi.mock("./api", () => ({
  api: {
    listCanvas: vi.fn(),
    createCanvas: vi.fn(),
    saveCanvas: vi.fn(),
    sendTurn: vi.fn(),
    postAction: vi.fn(),
    listArtifacts: vi.fn(),
    fileMeta: vi.fn(),
    runCanvas: vi.fn(),
    processMedia: vi.fn(),
    canvasRuns: vi.fn(),
    canvasRun: vi.fn(),
    cancelCanvasRun: vi.fn(),
  },
  errorMessage: (error: Error) => error.message,
  isApiError: () => false,
}));
vi.mock("./auth", () => ({ getToken: () => "owner", authHeaders: () => ({}), clearAuth: vi.fn() }));
const text: CanvasItem = {
  id: "text",
  kind: "generation",
  modality: "text",
  prompt: "Write a creative brief",
  x: 0,
  y: 0,
  width: 280,
  height: 240,
};
const image: CanvasItem = {
  id: "image",
  kind: "generation",
  modality: "image",
  prompt: "Create a campaign poster",
  x: 320,
  y: 0,
  width: 280,
  height: 240,
};
const file: ManagedFile = {
  root: "output",
  path: "poster.png",
  name: "poster.png",
  type: "file",
  mime: "image/png",
  size_bytes: 100,
  modified_at: 1,
};
let remote: CanvasDocument;

beforeEach(() => {
  vi.useFakeTimers();
  vi.spyOn(crypto.subtle, "digest").mockImplementation(async (_algorithm, data) => {
    const bytes = ArrayBuffer.isView(data)
      ? new Uint8Array(data.buffer, data.byteOffset, data.byteLength)
      : new Uint8Array(data);
    return new Uint8Array(createHash("sha256").update(bytes).digest()).buffer;
  });
  remote = {
    ...emptyCanvas(),
    items: [text, image],
    edges: [{ id: "brief-to-image", source: "text", target: "image" }],
  };
  vi.mocked(api.listCanvas).mockImplementation(async () => ({
    nodes: [
      {
        id: "board",
        meta: structuredClone(remote),
        revision: JSON.stringify(remote),
        updated_at: 1,
      },
    ],
    role: "owner",
  }));
  vi.mocked(api.saveCanvas).mockImplementation(async (_session, _id, document) => {
    remote = structuredClone(document);
    return { id: "board", revision: JSON.stringify(document) };
  });
  vi.mocked(api.listArtifacts).mockResolvedValue({
    items: [],
    has_more: false,
    offset: 0,
    limit: 50,
  });
  vi.mocked(api.fileMeta).mockResolvedValue(file);
  vi.mocked(api.postAction).mockResolvedValue({ accepted: true });
});
afterEach(() => {
  vi.restoreAllMocks();
  vi.clearAllTimers();
  vi.useRealTimers();
  vi.resetAllMocks();
});

async function setup(hold = false) {
  const stream = new SessionStream("session", vi.fn(), vi.fn());
  const release = vi.fn();
  vi.spyOn(stream, "retain").mockReturnValue(release);
  await stream.canvas.load();
  let sequence = 0;
  const submit = vi.spyOn(stream, "submitCanvasPrompt").mockImplementation(async (prompt) => {
    const id = `turn-${++sequence}`;
    stream.receive({ id: 0, event: "turn_start", data: JSON.stringify({ turn_id: id }) });
    if (!hold)
      setTimeout(() => {
        stream.receive({
          id: 0,
          event: "final",
          data: JSON.stringify({ turn_id: id, text: "Generated creative brief" }),
        });
        stream.receive({
          id: 0,
          event: "turn_end",
          data: JSON.stringify({ turn_id: id, status: "completed" }),
        });
      }, 10);
    vi.mocked(api.listArtifacts).mockResolvedValue({
      items: prompt.includes("this image generation")
        ? [
            {
              id: "art_poster",
              kind: "image",
              mime: "image/png",
              filename: file.name,
              size_bytes: 100,
              url: "",
              turn_id: id,
            },
          ]
        : [],
      has_more: false,
      offset: 0,
      limit: 50,
    });
    return id;
  });
  return { stream, runner: stream.canvasWorkflow, submit, release };
}

describe("executable canvas workflows", () => {
  it("submits an Agent task to the owning Chat with the retained version, without generating dependencies", async () => {
    remote = recordVersions(remote, image.id, [file], "", "original", image.prompt);
    remote = recordVersions(remote, text.id, [], "# Original script", "script", text.prompt);
    const task = createTask(remote, [image.id, text.id], "agent", []);
    remote = task.document;
    const node = remote.items.find((item) => item.id === task.id);
    if (node?.kind !== "generation") throw new Error("Task missing");
    node.prompt = "Compare the image with the script";
    vi.mocked(api.listCanvas).mockResolvedValueOnce({
      workflow_api: true,
      role: "owner",
      nodes: [{ id: "board", meta: remote, updated_at: 1, revision: "saved" }],
    });
    const { runner, submit } = await setup();
    const pending = runner.run([task.id]);
    await vi.advanceTimersByTimeAsync(100);
    await pending;
    expect(runner.getSnapshot().error).toBeNull();
    expect(submit).toHaveBeenCalledTimes(1);
    expect(submit.mock.calls[0][0]).toContain(node.prompt);
    expect(submit.mock.calls[0][0]).toContain("# Original script");
    expect(submit.mock.calls[0][1]).toEqual([file]);
    const display = fileMessageDisplay(submit.mock.calls[0][0]);
    expect(messageResources(display, "ses_owner")).toEqual({
      text: node.prompt,
      resources: taskInputs(remote, task.id).map((item) => {
        if (item.kind !== "generation") throw new Error("Expected a generated input");
        return expect.objectContaining({
          uri: `morph-canvas://ses_owner/${item.id}?version=${item.active_version}`,
        });
      }),
    });
    expect(api.runCanvas).not.toHaveBeenCalled();
    expect(remote.items.find((item) => item.id === task.id)).toMatchObject({
      status: "completed",
      output_text: "Generated creative brief",
      run_turn_id: "turn-1",
    });
  });
  it("uses only the two chosen media files and retains successive local results", async () => {
    const video = { ...file, name: "source.mp4", path: "source.mp4", mime: "video/mp4" };
    const audio = {
      ...file,
      name: "audio.m4a",
      path: "audio.m4a",
      mime: "audio/mp4",
      type: "file" as const,
    };
    const input = { ...image, modality: "video" as const };
    remote = recordVersions(
      {
        ...remote,
        items: [input, { ...image, kind: "file", id: "sound", file: audio }],
        edges: [],
      },
      input.id,
      [video],
      "",
      "old",
      input.prompt,
    );
    const task = createTask(remote, ["sound", input.id], "replace_audio", []);
    remote = task.document;
    expect(taskInputs(remote, task.id).map((item) => item.id)).toEqual([input.id, "sound"]);
    const { runner, submit } = await setup();
    vi.mocked(api.processMedia)
      .mockResolvedValueOnce({ ...video, path: "result.mp4" })
      .mockResolvedValueOnce({ ...video, path: "second.mp4" });
    await runner.run([task.id]);
    expect(runner.getSnapshot().error).toBeNull();
    expect(api.processMedia).toHaveBeenCalledWith(
      "session",
      { operation: "replace_audio" },
      [video, audio],
      expect.any(AbortSignal),
    );
    await runner.run([task.id]);
    const result = remote.items.find((item) => item.id === task.id);
    if (result?.kind !== "generation") throw new Error("No processed video");
    expect(result.versions).toHaveLength(2);
    expect(result.status).toBe("completed");
    expect(submit).not.toHaveBeenCalled();
    expect(api.runCanvas).not.toHaveBeenCalled();
    expect(remote.items.find((item) => item.id === input.id)).toMatchObject({
      versions: [{ turn_id: "old" }],
    });
  });
  it("does not regenerate missing inputs or let errors fall through to the model", async () => {
    const task = createTask(
      { ...remote, items: [{ ...image, modality: "video" }], edges: [] },
      [image.id],
      "extract_audio",
      [],
    );
    remote = task.document;
    const { runner, submit } = await setup();
    await runner.run([task.id]);
    expect(runner.getSnapshot().error).toMatch(/saved result/);
    expect(api.processMedia).not.toHaveBeenCalled();
    expect(submit).not.toHaveBeenCalled();
  });
  it("retains previous versions and the final choice when a new attempt is cancelled", async () => {
    remote = recordVersions(
      { ...remote, items: [image], edges: [] },
      image.id,
      [file],
      "",
      "previous",
      image.prompt,
    );
    const previous = (remote.items[0] as CanvasGeneration).versions?.[0];
    remote = chooseVersion(remote, image.id, previous?.id as string, true);
    const { stream, runner } = await setup(true);
    const running = runner.run([image.id]);
    await vi.advanceTimersByTimeAsync(0);
    await runner.cancel();
    await running;
    const node = stream.canvas.getSnapshot().document.items[0] as CanvasGeneration;
    expect(node.status).toBe("cancelled");
    expect(node.versions).toEqual([previous]);
    expect(node.final_version).toBe(previous?.id);
    expect(node.output_ids).toEqual([previous?.file_id]);
  });

  it("runs dependency steps, propagates text inputs and records actual output provenance", async () => {
    const { stream, runner, submit, release } = await setup();
    const running = runner.run(["image"]);
    await vi.advanceTimersByTimeAsync(50);
    await running;
    expect(submit).toHaveBeenCalledTimes(2);
    expect(submit.mock.calls[1][0]).toContain("Generated creative brief");
    expect(fileMessageDisplay(submit.mock.calls[0][0])).toBe(text.prompt);
    expect(fileMessageDisplay(submit.mock.calls[1][0])).toBe(image.prompt);
    const items = stream.canvas.getSnapshot().document.items;
    expect(items.filter((item) => item.kind === "generation").map((item) => item.status)).toEqual([
      "completed",
      "completed",
    ]);
    expect(items.find((item) => item.kind === "file")).toEqual(
      expect.objectContaining({
        provenance: { parent_id: "image", turn_id: "turn-2", prompt: image.prompt },
      }),
    );
    expect(runner.getSnapshot()).toEqual(
      expect.objectContaining({ running: false, completed: 2, total: 2, error: null }),
    );
    expect(release).toHaveBeenCalledOnce();
  });

  it("reuses a completed dependency when only the downstream node is run", async () => {
    remote.items = [
      {
        ...text,
        status: "completed",
        output_text: "Existing direction",
        fingerprint: await workflowFingerprint(remote, "text"),
      },
      image,
    ];
    const { runner, submit } = await setup();
    const running = runner.run(["image"]);
    await vi.advanceTimersByTimeAsync(30);
    await running;
    expect(submit).toHaveBeenCalledTimes(1);
    expect(submit.mock.calls[0][0]).toContain("Existing direction");
  });

  it("cancels the owning turn and never starts a downstream node", async () => {
    const { stream, runner, submit } = await setup(true);
    const running = runner.run(["image"]);
    await vi.advanceTimersByTimeAsync(0);
    await runner.cancel();
    await running;
    expect(submit).toHaveBeenCalledTimes(1);
    expect(api.postAction).toHaveBeenCalledWith("session", "cancel", { turn_id: "turn-1" });
    expect(runner.getSnapshot().running).toBe(false);
    expect(stream.canvas.getSnapshot().document.items[0]).toEqual(
      expect.objectContaining({ status: "cancelled" }),
    );
  });

  it("bounds a stalled backend with one total deadline and requests cancellation", async () => {
    const { stream, runner } = await setup(true);
    const running = runner.run(["text"]);
    await vi.advanceTimersByTimeAsync(0);
    stream.receive({
      id: 0,
      event: "turn_end",
      data: JSON.stringify({ turn_id: "unrelated", status: "completed" }),
    });
    await vi.advanceTimersByTimeAsync(15 * 60_000 + 300);
    await running;
    expect(runner.getSnapshot().error).toContain("15 minute deadline");
    expect(api.postAction).toHaveBeenCalledWith("session", "cancel", { turn_id: "turn-1" });
  });

  it("does not send empty prompts or execute workflows for shared viewers", async () => {
    remote.items = [{ ...text, prompt: "" }];
    remote.edges = [];
    const { runner, submit } = await setup();
    await runner.run(["text"]);
    expect(submit).not.toHaveBeenCalled();
    vi.mocked(api.listCanvas).mockResolvedValue({
      nodes: [{ id: "board", meta: remote, revision: "viewer", updated_at: 1 }],
      role: "viewer",
    });
    const viewer = new SessionStream("shared", vi.fn(), vi.fn());
    await viewer.canvas.load();
    await viewer.canvasWorkflow.run(["text"]);
    expect(viewer.canvasWorkflow.getSnapshot().error).toContain("owner");
  });

  it("does not start a model request after cancellation while saving", async () => {
    const { stream, runner, submit } = await setup();
    let saved!: () => void;
    vi.spyOn(stream.canvas, "flush").mockImplementationOnce(
      () =>
        new Promise<void>((resolve) => {
          saved = resolve;
        }),
    );
    const running = runner.run(["text"]);
    await vi.advanceTimersByTimeAsync(0);
    await runner.cancel();
    await running;
    expect(submit).not.toHaveBeenCalled();
    expect(runner.getSnapshot().running).toBe(false);
    saved();
  });

  it("fails missing media outputs and does not continue to a dependent node", async () => {
    remote.items = [image, { ...text, id: "caption" }];
    remote.edges = [{ id: "result", source: "image", target: "caption" }];
    const { runner, submit } = await setup();
    vi.mocked(api.fileMeta).mockRejectedValue(new Error("Generated artifact is unavailable"));
    const running = runner.run(["caption"]);
    await vi.advanceTimersByTimeAsync(50);
    await running;
    expect(submit).toHaveBeenCalledTimes(1);
    expect(runner.getSnapshot().error).toContain("unavailable");
  });

  it("marks dependent results stale when an upstream result changes without changing its prompt", async () => {
    const { stream, runner } = await setup();
    const running = runner.run(["image"]);
    await vi.advanceTimersByTimeAsync(50);
    await running;
    const document = stream.canvas.getSnapshot().document;
    const fingerprint = await workflowFingerprint(document, "image");
    stream.canvas.edit(
      document.items.map((item) =>
        item.id === "text" && item.kind === "generation"
          ? { ...item, output_text: "A new direction" }
          : item,
      ),
    );
    expect(stream.canvas.getSnapshot().document.items[1]).toEqual(
      expect.objectContaining({ status: "stale" }),
    );
    expect(await workflowFingerprint(stream.canvas.getSnapshot().document, "image")).not.toBe(
      fingerprint,
    );
  });
});

describe("durable server workflow client", () => {
  it("cancels one child branch without stopping its independent sibling or the Chat turn", async () => {
    vi.mocked(api.listCanvas).mockResolvedValue({ workflow_api: true, role: "owner", nodes: [] });
    const { runner, stream } = await setup();
    const record = {
      id: "parallel-run",
      session_id: "session",
      author: "owner",
      revision: "r",
      updated_at: 1,
      value: {
        turn_id: "chat-turn",
        status: "running" as const,
        completed: 0,
        total: 2,
        request: { request_id: "parallel-run", revision: "0", node_ids: ["first", "second"] },
        steps: [
          { node_id: "first", status: "running", agent_id: "/root/first" },
          { node_id: "second", status: "running", agent_id: "/root/second" },
        ],
      },
    };
    vi.mocked(api.canvasRuns).mockResolvedValue({ items: [record] });
    await runner.syncRemote();
    vi.mocked(api.canvasRun).mockResolvedValue(record);
    await runner.syncRemote();
    expect(api.canvasRun).toHaveBeenCalledWith("session", "parallel-run");
    const stop = vi.spyOn(stream, "stop").mockResolvedValue();
    vi.mocked(api.cancelCanvasRun).mockResolvedValue({
      ...record,
      value: {
        ...record.value,
        steps: [{ ...record.value.steps[0], status: "cancelled" }, record.value.steps[1]],
      },
    });
    await runner.cancel("first");
    expect(api.cancelCanvasRun).toHaveBeenCalledWith("session", "parallel-run", "first");
    expect(runner.getSnapshot()).toMatchObject({
      running: true,
      current: "second",
      active: ["second"],
    });
    expect(stop).not.toHaveBeenCalled();
    stream.destroy();
  });
  it("retries only unfinished targets and retains completed steps as reusable dependencies", async () => {
    vi.mocked(api.listCanvas).mockResolvedValue({ workflow_api: true, role: "owner", nodes: [] });
    const { runner, stream } = await setup();
    vi.mocked(api.canvasRuns).mockResolvedValue({
      items: [
        {
          id: "failed-run",
          session_id: "session",
          author: "owner",
          revision: "r",
          updated_at: 1,
          value: {
            status: "failed",
            completed: 1,
            total: 2,
            request: { request_id: "failed-run", revision: "0", node_ids: ["done", "failed"] },
            steps: [
              { node_id: "done", status: "completed" },
              { node_id: "failed", status: "cancelled" },
            ],
          },
        },
      ],
    });
    await runner.syncRemote();
    vi.mocked(api.runCanvas).mockRejectedValueOnce(new Error("offline"));
    vi.mocked(api.canvasRun).mockRejectedValueOnce(new Error("offline"));
    await runner.retryIncomplete("done");
    expect(api.runCanvas).not.toHaveBeenCalled();
    await runner.retryIncomplete("failed");
    expect(api.runCanvas).toHaveBeenCalledWith(
      "session",
      expect.objectContaining({
        node_ids: ["failed"],
        retry_of: "failed-run",
      }),
      expect.any(AbortSignal),
    );
    stream.destroy();
  });
  it("attaches an empty Canvas submission to the ordinary Chat turn without consuming its draft", async () => {
    vi.mocked(api.listCanvas).mockResolvedValue({ workflow_api: true, role: "owner", nodes: [] });
    const { stream, runner } = await setup();
    stream.setDraft("Keep this unsent thought");
    stream.quoteReply({ id: "quote", text: "Keep the quote" });
    vi.mocked(api.runCanvas).mockResolvedValue({
      id: "chat-run",
      session_id: "session",
      author: "owner",
      revision: "r",
      updated_at: 1,
      value: {
        turn_id: "chat-turn",
        status: "running",
        completed: 0,
        total: 1,
        request: { request_id: "chat-run", revision: "0", node_ids: ["a"] },
        steps: [{ node_id: "a", status: "pending" }],
      },
    });
    await runner.run(["a"]);
    expect(api.sendTurn).not.toHaveBeenCalled();
    expect(stream.getSnapshot().state.turnId).toBe("chat-turn");
    expect(stream.getSnapshot().state.items[0]).toMatchObject({
      kind: "user",
      turnId: "chat-turn",
      delivery: "delivered",
      feedback: false,
    });
    expect(stream.getSnapshot().draft).toBe("Keep this unsent thought");
    expect(stream.getSnapshot().quote?.id).toBe("quote");
    stream.receive({
      id: 1,
      event: "tool_call",
      data: JSON.stringify({
        turn_id: "chat-turn",
        tool: "spawn_agent",
        tool_call_id: "parallel",
        args: {},
      }),
    });
    expect(stream.getSnapshot().state.items.at(-1)).toMatchObject({
      kind: "tool",
      tool: "spawn_agent",
      turnId: "chat-turn",
      status: "running",
    });
    await runner.run(["b"]);
    expect(api.runCanvas).toHaveBeenCalledOnce();
    stream.destroy();
  });
  it("recovers simultaneous active steps from the server and ignores overlapping polls", async () => {
    vi.mocked(api.listCanvas).mockResolvedValue({ workflow_api: true, role: "owner", nodes: [] });
    const { runner, stream } = await setup();
    const record = {
      id: "run",
      session_id: "session",
      author: "owner",
      revision: "r",
      updated_at: 1,
      value: {
        turn_id: "recovered-chat-turn",
        status: "running" as const,
        completed: 0,
        total: 2,
        request: { request_id: "run", revision: "0", node_ids: ["a", "b"] },
        steps: [
          { node_id: "a", status: "running" },
          { node_id: "b", status: "running" },
        ],
      },
    };
    let resolve: (value: { items: (typeof record)[] }) => void = () => {};
    vi.mocked(api.canvasRuns).mockImplementation(
      () =>
        new Promise((done) => {
          resolve = done;
        }),
    );
    const sync = runner.syncRemote();
    await runner.syncRemote();
    expect(api.canvasRuns).toHaveBeenCalledOnce();
    resolve({ items: [record] });
    await sync;
    expect(runner.getSnapshot()).toMatchObject({ running: true, active: ["a", "b"], total: 2 });
    expect(stream.getSnapshot().state.turnId).toBeNull();
    vi.mocked(api.cancelCanvasRun).mockResolvedValue({
      ...record,
      value: { ...record.value, status: "cancelled" },
    });
    await runner.cancel();
    expect(runner.getSnapshot().running).toBe(false);
  });
  it("recovers a 285-step run after a lost acknowledgement without resubmitting", async () => {
    vi.mocked(api.listCanvas).mockResolvedValue({ workflow_api: true, role: "owner", nodes: [] });
    const { stream, runner } = await setup();
    const targets = Array.from({ length: 285 }, (_, i) => `step-${i}`);
    vi.mocked(api.runCanvas).mockImplementation(() => new Promise(() => {}));
    vi.mocked(api.canvasRun).mockImplementation(async (session, id) => ({
      id,
      session_id: session,
      author: "owner",
      revision: "r",
      updated_at: 1,
      value: {
        turn_id: "batch",
        status: "running",
        completed: 0,
        total: targets.length,
        request: { request_id: id, revision: "0", node_ids: targets },
        steps: targets.map((node_id) => ({ node_id, status: "pending" })),
      },
    }));
    const submitting = runner.run(targets);
    await vi.advanceTimersByTimeAsync(30_000);
    await submitting;
    const [, request, transport] = vi.mocked(api.runCanvas).mock.calls[0];
    expect(transport?.aborted).toBe(true);
    expect(api.canvasRun).toHaveBeenCalledWith(
      "session",
      request.request_id,
      expect.any(AbortSignal),
    );
    expect(runner.getSnapshot()).toMatchObject({ running: true, total: 285, error: null });
    expect(stream.getSnapshot().state.turnId).toBe("batch");
    expect(api.runCanvas).toHaveBeenCalledOnce();
    expect(api.cancelCanvasRun).not.toHaveBeenCalled();
    stream.destroy();
  });
  it("does not present an old success as confirmation of an uncertain submission", async () => {
    vi.mocked(api.listCanvas).mockResolvedValue({ workflow_api: true, role: "owner", nodes: [] });
    const { stream, runner } = await setup();
    vi.mocked(api.runCanvas).mockRejectedValueOnce(new TypeError("connection lost"));
    vi.mocked(api.canvasRun).mockRejectedValueOnce(new TypeError("offline"));
    vi.mocked(api.canvasRuns).mockResolvedValue({
      items: [
        {
          id: "old",
          session_id: "session",
          author: "owner",
          revision: "r",
          updated_at: 1,
          value: {
            status: "completed",
            completed: 1,
            total: 1,
            request: { request_id: "old", revision: "0", node_ids: ["a"] },
            steps: [{ node_id: "a", status: "completed" }],
          },
        },
      ],
    });
    await runner.run(["a"]);
    const request = vi.mocked(api.runCanvas).mock.calls[0][1];
    await runner.syncRemote();
    expect(runner.getSnapshot()).toMatchObject({
      running: false,
      completed: 0,
      unconfirmedId: request.request_id,
    });
    expect(api.runCanvas).toHaveBeenCalledOnce();
    stream.destroy();
  });
  it("cancels the exact late accepted run after cancellation during submission", async () => {
    vi.mocked(api.listCanvas).mockResolvedValue({ workflow_api: true, role: "owner", nodes: [] });
    const { runner } = await setup();
    const record = {
      id: "late",
      session_id: "session",
      author: "owner",
      revision: "r",
      updated_at: 1,
      value: {
        status: "queued" as const,
        completed: 0,
        total: 1,
        request: { request_id: "late", revision: "0", node_ids: ["a"] },
        steps: [{ node_id: "a", status: "pending" }],
      },
    };
    let accept: (value: typeof record) => void = () => {};
    vi.mocked(api.runCanvas).mockImplementation(
      () =>
        new Promise((done) => {
          accept = done;
        }),
    );
    vi.mocked(api.cancelCanvasRun).mockResolvedValue({
      ...record,
      value: { ...record.value, status: "cancelled" },
    });
    const running = runner.run(["a"]);
    await vi.advanceTimersByTimeAsync(0);
    expect(api.runCanvas).toHaveBeenCalledOnce();
    await runner.cancel();
    await running;
    accept(record);
    await vi.advanceTimersByTimeAsync(0);
    expect(api.cancelCanvasRun).toHaveBeenCalledWith("session", "late");
    expect(runner.getSnapshot().running).toBe(false);
  });
});

it("keeps each branch's latest queue position until the matching tool is admitted", async () => {
  const { stream, runner } = await setup(true);
  const running = runner.run(["image"]);
  await vi.advanceTimersByTimeAsync(0);
  const receive = (name: string, call: string) =>
    stream.receive({
      id: 0,
      event: "runtime_event",
      data: JSON.stringify({
        agent_id: "/root/depth",
        event: { name, data: { tool_call_id: call, text: "Waiting for gpu (queue #2)" } },
      }),
    });
  receive("tool.queued", "current");
  receive("tool.admitted", "previous");
  expect(runner.getSnapshot().queues?.["/root/depth"]).toEqual({
    call: "current",
    text: "Waiting for gpu (queue #2)",
  });
  receive("tool.admitted", "current");
  expect(runner.getSnapshot().queues).toEqual({});
  receive("tool.queued", "next");
  await runner.cancel();
  await running;
  expect(runner.getSnapshot().queues).toEqual({});
});

it("does not publish a settled run or fetch the live board again for the same revision", async () => {
  vi.mocked(api.listCanvas).mockResolvedValue({ workflow_api: true, role: "owner", nodes: [] });
  const { runner, stream } = await setup();
  const store = stream.canvas;
  vi.spyOn(store, "getSnapshot").mockReturnValue({
    ...store.getSnapshot(),
    live: {} as NonNullable<ReturnType<typeof store.getSnapshot>["live"]>,
  });
  const sync = vi.spyOn(store, "sync").mockResolvedValue();
  const run = {
    id: "done",
    session_id: "session",
    author: "owner",
    revision: "r",
    updated_at: 1,
    value: {
      status: "completed" as const,
      completed: 1,
      total: 1,
      request: { request_id: "done", revision: "0", node_ids: ["a"] },
      steps: [{ node_id: "a", status: "completed" }],
    },
  };
  vi.mocked(api.canvasRuns).mockImplementation(async () => ({ items: [structuredClone(run)] }));
  const changed = vi.fn();
  runner.subscribe(changed);
  await runner.syncRemote();
  await runner.syncRemote();
  expect(changed).toHaveBeenCalledOnce();
  expect(sync).toHaveBeenCalledOnce();
  run.revision = "new";
  await runner.syncRemote();
  expect(changed).toHaveBeenCalledTimes(2);
  stream.destroy();
});
