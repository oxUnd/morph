import { afterEach, describe, expect, it, vi } from "vitest";
import { api } from "./api";
import { canvasFile, emptyCanvas } from "./canvas";
import { canvasAgentPrompt, canvasSelectionContext } from "./canvas-selection";
import { fileMention } from "./file-mentions";
import type { ManagedFile } from "./files";
import { fileResource, messageWithResources } from "./input-resources";
import { SessionStreams } from "./session-streams";
import { mergeTranscript } from "./transcript";

vi.mock("./auth", () => ({ authHeaders: () => ({}), clearAuth: vi.fn() }));
vi.mock("./api", () => ({
  api: { sendTurn: vi.fn(), postAction: vi.fn(), uploadFile: vi.fn() },
  errorMessage: (error: Error) => error.message,
}));
afterEach(() => {
  vi.unstubAllGlobals();
  vi.clearAllMocks();
  vi.useRealTimers();
});

it("sends exact historical mention references once and preserves the draft when sending fails", async () => {
  const { registry } = fixture();
  const stream = registry.get("mentions");
  const file = { root: "output" as const, path: "earlier/same.pdf" };
  const text = `Compare ${fileMention("same.pdf", file)} and ${fileMention("same.pdf", file)}`;
  stream.setDraft(text);
  vi.mocked(api.sendTurn).mockRejectedValueOnce(new Error("Offline"));
  await expect(stream.sendPrompt(text)).rejects.toThrow("Offline");
  expect(api.sendTurn).toHaveBeenCalledWith("mentions", text, [file]);
  expect(stream.getSnapshot().draft).toBe(text);
  expect(stream.getSnapshot().files).toHaveLength(0);
  vi.mocked(api.sendTurn).mockResolvedValueOnce({ turn_id: "mentioned", status: "running" });
  await stream.sendPrompt(text);
  expect(stream.getSnapshot().draft).toBe("");
  registry.dispose();
});

it("applies the shared file limit to inline mentions before dispatching a turn", async () => {
  const { registry } = fixture();
  const stream = registry.get("mentions");
  const text = Array.from({ length: 17 }, (_, index) =>
    fileMention("file.pdf", { root: "output", path: `${index}.pdf` }),
  ).join(" ");
  stream.setDraft(text);
  await stream.sendPrompt(text);
  expect(api.sendTurn).not.toHaveBeenCalled();
  expect(stream.getSnapshot().draft).toBe(text);
  expect(stream.getSnapshot().error).toContain("16 files");
  expect(stream.getSnapshot().state.items).toHaveLength(0);
  registry.dispose();
});
function event(type: string, data: unknown, id = 0) {
  return { id, event: type, data: JSON.stringify(data) };
}
function fixture() {
  const signals: AbortSignal[] = [];
  vi.stubGlobal(
    "fetch",
    vi.fn((_url, init: RequestInit) => {
      signals.push(init.signal as AbortSignal);
      return new Promise((_resolve, reject) =>
        init.signal?.addEventListener("abort", () =>
          reject(new DOMException("Aborted", "AbortError")),
        ),
      );
    }),
  );
  const refresh = vi.fn();
  const registry = new SessionStreams(refresh);
  return { registry, signals, refresh };
}

it("paces only Chat renders, keeping all deltas and flushing the latest text at boundaries", () => {
  vi.useFakeTimers();
  const { registry } = fixture();
  const stream = registry.get("streaming");
  const immediate = vi.fn();
  const chat = vi.fn();
  stream.subscribe(immediate);
  const unsubscribe = stream.subscribeChat(chat);
  const send = (text: string) => stream.receive(event("thought", { turn_id: "turn", text }));
  send("A");
  expect(chat).toHaveBeenCalledTimes(1);
  send("B");
  send("C");
  expect(immediate).toHaveBeenCalledTimes(3);
  expect(stream.getSnapshot().state.items.at(-1)).toMatchObject({ text: "ABC" });
  expect(chat).toHaveBeenCalledTimes(1);
  vi.advanceTimersByTime(60);
  expect(chat).toHaveBeenCalledTimes(2);
  send("D");
  stream.receive(event("final", { turn_id: "turn", text: "ABCD" }));
  expect(stream.getSnapshot().state.items.at(-1)).toMatchObject({ kind: "final", text: "ABCD" });
  expect(chat).toHaveBeenCalledTimes(3);
  vi.advanceTimersByTime(200);
  expect(chat).toHaveBeenCalledTimes(3);
  send("More");
  send(" text");
  stream.setDraft("Draft");
  expect(chat).toHaveBeenCalledTimes(5);
  send(".");
  send("!");
  unsubscribe();
  vi.advanceTimersByTime(200);
  expect(chat).toHaveBeenCalledTimes(6);
  registry.dispose();
});

it("keeps replay cursors current without repainting Chat for unrelated events", () => {
  const { registry } = fixture();
  const stream = registry.get("status");
  const chat = vi.fn();
  stream.subscribeChat(chat);
  const items = stream.getSnapshot().state.items;
  stream.receive(event("runtime_event", { event: { name: "child.progress" } }, 7));
  expect(stream.getSnapshot().state.lastEventId).toBe(7);
  expect(stream.getSnapshot().state.items).toBe(items);
  expect(chat).not.toHaveBeenCalled();
  stream.receive(event("runtime_event", { event: { name: "process.started" } }, 8));
  expect(chat).toHaveBeenCalledTimes(1);
  stream.receive(event("reasoning", { turn_id: "turn", text: "First" }, 9));
  stream.receive(event("reasoning", { turn_id: "turn", text: " next" }, 10));
  expect(chat).toHaveBeenCalledTimes(2);
  stream.receive(event("thought", { turn_id: "turn", text: "Answer" }, 11));
  expect(chat).toHaveBeenCalledTimes(3);
  stream.receive(event("thought", { turn_id: "turn", text: " text" }, 12));
  stream.receive(
    event(
      "approval_required",
      {
        turn_id: "turn",
        message: "Confirm",
        data: { request_id: "request", tool: "exec" },
      },
      13,
    ),
  );
  expect(chat).toHaveBeenCalledTimes(4);
  expect(stream.getSnapshot().state.pending[0]?.id).toBe("request");
  registry.dispose();
});

it("refreshes the owning session when background naming finishes after its turn", () => {
  const { registry, refresh } = fixture();
  const stream = registry.get("named");
  stream.receive(event("runtime_event", { event: { name: "session.title", phase: "begin" } }));
  stream.receive(event("turn_start", { turn_id: "foreground" }));
  stream.receive(event("turn_end", { turn_id: "foreground", status: "completed" }));
  refresh.mockClear();
  stream.receive(event("runtime_event", { event: { name: "session.title", phase: "end" } }));
  expect(refresh).toHaveBeenCalledExactlyOnceWith("named");
  expect(stream.getSnapshot().state.turnId).toBeNull();
  registry.dispose();
});

describe("canvas selection context", () => {
  const file: ManagedFile = {
    root: "output",
    path: "reference.png",
    name: "reference.png",
    type: "file",
    mime: "image/png",
    size_bytes: 10,
    modified_at: 1,
  };

  it("passes real task intent to runtime naming without removing stored canvas context", async () => {
    const { registry } = fixture();
    const stream = registry.get("canvas");
    const resource = {
      uri: "morph-canvas://canvas/selected",
      name: "A rabbit story",
      kind: "note" as const,
    };
    stream.attachResources([resource]);
    stream.setDraft("Make the background blue");
    const prompt = stream.getSnapshot().draft;
    const attachments = stream.getSnapshot().resources ?? [];
    vi.mocked(api.sendTurn).mockResolvedValue({ turn_id: "named", status: "running" });
    await stream.sendPrompt(prompt);
    expect(api.sendTurn).toHaveBeenCalledWith(
      "canvas",
      messageWithResources(prompt, attachments),
      [],
      "Make the background blue\n\nA rabbit story",
      [{ uri: resource.uri }],
    );
    expect(stream.getSnapshot().draft).toBe("");
    registry.dispose();
  });

  it("starts a canvas turn without consuming the message draft, quote or existing attachments", async () => {
    const { registry } = fixture();
    const stream = registry.get("canvas");
    stream.setDraft("Keep my unsent message");
    stream.attach({ ...file, path: "draft.png" });
    stream.quoteReply({ id: "quoted", text: "Keep this quote" });
    vi.mocked(api.sendTurn).mockResolvedValue({ turn_id: "canvas-turn", status: "running" });
    expect(await stream.submitCanvasPrompt("Run one image step", [file])).toBe("canvas-turn");
    expect(api.sendTurn).toHaveBeenCalledWith("canvas", "Run one image step", [
      { root: "output", path: "reference.png" },
    ]);
    expect(stream.getSnapshot().draft).toBe("Keep my unsent message");
    expect(stream.getSnapshot().quote?.id).toBe("quoted");
    expect(stream.getSnapshot().files[0].file.path).toBe("draft.png");
    registry.dispose();
  });

  it("merges live and saved Agent tasks even when the server appends local file metadata", async () => {
    const { registry } = fixture();
    const stream = registry.get("ses_owner");
    const geometry = { x: 0, y: 0, width: 200, height: 200 };
    const document = {
      ...emptyCanvas(),
      items: [
        { ...geometry, kind: "file" as const, id: "art", file: canvasFile(file) },
        {
          ...geometry,
          kind: "note" as const,
          id: "script",
          title: "Script",
          text: "# Original source",
        },
      ],
    };
    const selected = canvasSelectionContext(document, document.items);
    const prompt = canvasAgentPrompt("Check the script", selected);
    vi.mocked(api.sendTurn).mockResolvedValue({ turn_id: "agent", status: "running" });
    await stream.submitCanvasPrompt(prompt, selected.files);
    expect(api.sendTurn).toHaveBeenCalledWith(
      "ses_owner",
      expect.stringContaining("# Original source"),
      [{ root: file.root, path: file.path }],
    );
    const live = stream.getSnapshot().state.items;
    const merged = mergeTranscript(
      [
        {
          id: 1,
          role: "user",
          turn_id: "agent",
          token_count: 0,
          compressed: 0,
          created_at: 0,
          content: `${prompt}\n\nAttached local files for file and media tools:\n[{"path":"/private/reference.png","mime":"image/png"}]`,
        },
      ],
      live,
    );
    for (const items of [live, merged]) {
      expect(items).toHaveLength(1);
      expect(items[0]).toMatchObject({
        kind: "user",
        text: expect.stringContaining("Check the script"),
      });
      expect(JSON.stringify(items)).not.toMatch(/Work on these|Original source|private/);
    }
    registry.dispose();
  });

  it("attaches typed resources without changing draft text or submitting a turn", () => {
    const { registry } = fixture();
    const stream = registry.get("canvas");
    stream.setDraft("Make three variations.");
    stream.attach(file);
    expect(
      stream.attachResources([fileResource(file), fileResource({ ...file, path: "second.png" })]),
    ).toBe(true);
    expect(stream.getSnapshot().draft).toBe("Make three variations.");
    expect(stream.getSnapshot().files).toHaveLength(1);
    expect(stream.getSnapshot().resources).toHaveLength(2);
    expect(stream.getSnapshot().focusVersion).toBe(2);
    expect(api.sendTurn).not.toHaveBeenCalled();
    registry.dispose();
  });

  it("rejects an oversized resource selection atomically", () => {
    const { registry } = fixture();
    const stream = registry.get("canvas");
    stream.setDraft("Keep this");
    stream.attach(file);
    const before = stream.getSnapshot();
    expect(
      stream.attachResources(
        Array.from({ length: 16 }, (_, index) => fileResource({ ...file, path: `${index}.png` })),
      ),
    ).toBe(false);
    expect(stream.getSnapshot().files).toBe(before.files);
    expect(stream.getSnapshot().resources).toBe(before.resources);
    expect(stream.getSnapshot().draft).toBe(before.draft);
    expect(api.sendTurn).not.toHaveBeenCalled();
    registry.dispose();
  });

  it("deduplicates resource identity and retains the selected version without inline JSON", () => {
    const { registry } = fixture();
    const stream = registry.get("canvas");
    stream.setDraft("Existing direction");
    const resource = {
      uri: "morph-canvas://canvas/chosen?version=v1",
      name: "Chosen result",
      kind: "generation" as const,
      file,
    };
    expect(stream.attachResources([resource, resource])).toBe(true);
    expect(stream.getSnapshot().resources).toHaveLength(1);
    expect(stream.getSnapshot().draft).toBe("Existing direction");
    expect(api.sendTurn).not.toHaveBeenCalled();
    registry.dispose();
  });
});

describe("generation retry messages", () => {
  const file: ManagedFile = {
    root: "output",
    path: "puppy.jpg",
    name: "puppy.jpg",
    type: "file",
    mime: "image/jpeg",
    size_bytes: 100,
    modified_at: 1,
    generation: { prompt: "A schnauzer puppy.\n\n暖色背景。", tool: "img_gen" },
  };

  it.each([
    { mime: "image/jpeg", kind: "image" },
    { mime: "video/mp4", kind: "video" },
    { mime: "audio/wav", kind: "audio" },
  ])("starts a new $kind message without consuming the composer draft", async ({ mime, kind }) => {
    const { registry } = fixture();
    const stream = registry.get("generation");
    const text = `Generate a new ${kind} using this generation prompt:\n\n${file.generation?.prompt}`;
    stream.setDraft(text);
    stream.attach(file);
    const quote = { id: "quoted", text: "An unrelated response" };
    stream.quoteReply(quote);
    const files = stream.getSnapshot().files;
    vi.mocked(api.sendTurn).mockResolvedValueOnce({ turn_id: "new", status: "running" });
    await stream.retryGeneration({ ...file, mime });
    expect(api.sendTurn).toHaveBeenCalledExactlyOnceWith("generation", text);
    expect(api.postAction).not.toHaveBeenCalled();
    expect(stream.getSnapshot().state.items[0]).toMatchObject({ kind: "user", text });
    expect(stream.getSnapshot().state.turnId).toBe("new");
    expect(stream.getSnapshot().draft).toBe(text);
    expect(stream.getSnapshot().files).toBe(files);
    expect(stream.getSnapshot().quote).toBe(quote);
    registry.dispose();
  });

  it("rejects retries during a running turn instead of steering that turn", async () => {
    const { registry } = fixture();
    const stream = registry.get("generation");
    stream.receive(event("turn_start", { turn_id: "current" }));
    await expect(stream.retryGeneration(file)).rejects.toThrow("current turn to finish");
    expect(api.postAction).not.toHaveBeenCalled();
    expect(api.sendTurn).not.toHaveBeenCalled();
    expect(stream.getSnapshot().state.items).toEqual([]);
    registry.dispose();
  });

  it("retains the draft and prompt after failure and prevents concurrent retries", async () => {
    const { registry } = fixture();
    const stream = registry.get("generation");
    stream.setDraft("Keep this draft");
    vi.mocked(api.sendTurn).mockRejectedValueOnce(new Error("Offline"));
    await expect(stream.retryGeneration(file)).rejects.toThrow("Offline");
    expect(stream.getSnapshot().draft).toBe("Keep this draft");
    expect(stream.getSnapshot().state.items).toEqual([]);
    let accept!: (data: { turn_id: string; status: string }) => void;
    vi.mocked(api.sendTurn).mockReturnValueOnce(
      new Promise((resolve) => {
        accept = resolve;
      }),
    );
    const retry = stream.retryGeneration(file);
    await expect(stream.retryGeneration(file)).rejects.toThrow("current turn to finish");
    expect(api.sendTurn).toHaveBeenCalledTimes(2);
    accept({ turn_id: "retried", status: "running" });
    await retry;
    expect(stream.getSnapshot().draft).toBe("Keep this draft");
    expect(stream.getSnapshot().state.turnId).toBe("retried");
    registry.dispose();
  });

  it("rejects files with no recorded prompt", async () => {
    const { registry } = fixture();
    await expect(
      registry.get("generation").retryGeneration({ ...file, generation: {} }),
    ).rejects.toThrow("prompt is unavailable");
    expect(api.sendTurn).not.toHaveBeenCalled();
    registry.dispose();
  });
});

describe("session stream ownership", () => {
  it("refreshes files without reloading conversation history for file-only changes", () => {
    const refresh = vi.fn();
    const files = vi.fn();
    const registry = new SessionStreams(refresh, files);
    const stream = registry.get("files");
    stream.receive(
      event("artifact_ready", { id: "art_new", filename: "new.png", turn_id: "turn" }),
    );
    expect(files).toHaveBeenCalledWith("files");
    expect(refresh).not.toHaveBeenCalled();
    stream.receive(event("snapshot", { sequence: 0, status: "idle", messages: [] }));
    expect(refresh).toHaveBeenCalledWith("files");
    registry.dispose();
  });
  it("keeps full quoted responses with each draft and retains them after failed sends", async () => {
    const { registry } = fixture();
    const stream = registry.get("quoted");
    const quote = {
      id: "answer",
      text: "First paragraph\n\n![Result](morph-file://output/result.png)\n\nLast paragraph",
    };
    stream.setDraft("Make this smaller");
    stream.quoteReply(quote);
    expect(stream.getSnapshot().draft).toBe("Make this smaller");
    expect(registry.get("other").getSnapshot().quote).toBeNull();
    vi.mocked(api.sendTurn).mockRejectedValueOnce(new Error("Offline"));
    await expect(stream.sendPrompt("Make this smaller")).rejects.toThrow("Offline");
    expect(stream.getSnapshot().quote).toBe(quote);
    expect(stream.getSnapshot().draft).toBe("Make this smaller");
    vi.mocked(api.sendTurn).mockResolvedValueOnce({ turn_id: "accepted", status: "queued" });
    await stream.sendPrompt("Make this smaller");
    expect(api.sendTurn).toHaveBeenLastCalledWith(
      "quoted",
      "Quoted Morph response:\n> First paragraph\n> \n> ![Result](morph-file://output/result.png)\n> \n> Last paragraph\n\nMake this smaller",
    );
    expect(stream.getSnapshot().quote).toBeNull();
    registry.dispose();
  });

  it("preserves replacement quotes and new draft edits during an accepted request", async () => {
    const { registry } = fixture();
    const stream = registry.get("quoted");
    stream.quoteReply({ id: "first", text: "First answer" });
    stream.setDraft("Submitted draft");
    let accept!: (value: { turn_id: string; status: string }) => void;
    vi.mocked(api.sendTurn).mockReturnValueOnce(
      new Promise((resolve) => {
        accept = resolve;
      }),
    );
    const sending = stream.sendPrompt("Submitted draft");
    const next = { id: "second", text: "Second answer" };
    stream.quoteReply(next);
    stream.setDraft("Next draft");
    accept({ turn_id: "accepted", status: "queued" });
    await sending;
    expect(stream.getSnapshot().quote).toBe(next);
    expect(stream.getSnapshot().draft).toBe("Next draft");
    stream.removeQuote();
    expect(stream.getSnapshot().quote).toBeNull();
    expect(stream.getSnapshot().draft).toBe("Next draft");
    registry.dispose();
  });

  it("sends a quote without added text through the current turn feedback queue", async () => {
    const { registry } = fixture();
    const stream = registry.get("quoted");
    stream.receive(event("turn_start", { turn_id: "running" }));
    stream.quoteReply({ id: "answer", text: "A full answer\nwith two lines" });
    vi.mocked(api.postAction).mockResolvedValueOnce({ accepted: true });
    await stream.sendPrompt("");
    expect(api.postAction).toHaveBeenLastCalledWith("quoted", "prompt", {
      turn_id: "running",
      text: "Quoted Morph response:\n> A full answer\n> with two lines",
      expedite: false,
    });
    expect(stream.getSnapshot().quote).toBeNull();
    registry.dispose();
  });

  it("keeps reusable files with each draft and sends them through the running turn queue", async () => {
    const { registry } = fixture();
    const first = registry.get("first");
    const second = registry.get("second");
    const file = {
      root: "output" as const,
      path: "image.png",
      name: "image.png",
      mime: "image/png",
      type: "file" as const,
      size_bytes: 10,
      modified_at: 1,
    };
    first.attach(file);
    first.attach(file);
    expect(first.getSnapshot().files).toHaveLength(1);
    expect(second.getSnapshot().files).toHaveLength(0);
    first.setDraft("Edit this");
    first.receive(event("turn_start", { turn_id: "running" }));
    vi.mocked(api.postAction).mockRejectedValueOnce(new Error("Try again"));
    await expect(first.sendPrompt("Edit this")).rejects.toThrow("Try again");
    expect(first.getSnapshot().files).toHaveLength(1);
    expect(first.getSnapshot().draft).toBe("Edit this");
    vi.mocked(api.postAction).mockResolvedValue({ accepted: true });
    await first.sendPrompt("Edit this");
    expect(api.postAction).toHaveBeenLastCalledWith(
      "first",
      "prompt",
      expect.objectContaining({
        turn_id: "running",
        expedite: false,
        attachments: [{ root: "output", path: "image.png" }],
      }),
    );
    expect(first.getSnapshot().files).toHaveLength(0);
    expect(first.getSnapshot().draft).toBe("");
    registry.dispose();
  });
  it("releases idle HTTP slots in hidden tabs and resumes once from the last event", async () => {
    vi.useFakeTimers();
    const visibility = vi.spyOn(document, "visibilityState", "get").mockReturnValue("visible");
    const { registry, signals } = fixture();
    try {
      const idle = registry.get("idle");
      idle.setDraft("Keep this draft");
      idle.retain();
      idle.receive(event("ready", { resume_from: 71 }));
      const busy = registry.get("busy");
      busy.retain();
      busy.receive(event("turn_start", { turn_id: "chat" }));
      visibility.mockReturnValue("hidden");
      registry.visibilityChanged();
      expect(signals.map((signal) => signal.aborted)).toEqual([true, false]);
      busy.receive(event("turn_end", { turn_id: "chat" }));
      expect(signals[1].aborted).toBe(true);
      const leave = registry.get("opened-hidden").retain();
      leave();
      await vi.advanceTimersByTimeAsync(10_000);
      expect(fetch).toHaveBeenCalledTimes(2);
      visibility.mockReturnValue("visible");
      registry.visibilityChanged();
      registry.visibilityChanged();
      expect(fetch).toHaveBeenCalledTimes(4);
      expect(fetch).toHaveBeenNthCalledWith(
        3,
        "/api/sessions/idle/events",
        expect.objectContaining({ headers: expect.objectContaining({ "Last-Event-ID": "71" }) }),
      );
      expect(idle.getSnapshot().draft).toBe("Keep this draft");
      expect(api.postAction).not.toHaveBeenCalled();
    } finally {
      registry.dispose();
      visibility.mockRestore();
    }
  });
  it("keeps running sessions independent off screen and closes idle background streams", async () => {
    vi.useFakeTimers();
    const { registry, signals } = fixture();
    const first = registry.get("one"),
      second = registry.get("two");
    const leaveFirst = first.retain();
    first.receive(event("turn_start", { turn_id: "first" }));
    first.setDraft("Keep this draft");
    leaveFirst();
    const leaveSecond = second.retain();
    second.receive(event("turn_start", { turn_id: "second" }));
    second.setDraft("Independent draft");
    await vi.advanceTimersByTimeAsync(150);
    expect(signals[0].aborted).toBe(false);
    first.receive(event("final", { turn_id: "first", text: "Background reply" }));
    first.receive(event("turn_end", { turn_id: "first" }));
    expect(signals[0].aborted).toBe(true);
    expect(signals[1].aborted).toBe(false);
    expect(registry.getSnapshot().one).toMatchObject({ running: false, unread: true });
    expect(second.getSnapshot().state.turnId).toBe("second");
    expect(first.getSnapshot().draft).toBe("Keep this draft");
    expect(second.getSnapshot().draft).toBe("Independent draft");
    leaveSecond();
    registry.dispose();
  });
  it("queues feedback for the exact turn and waits for the consumption event to confirm delivery", async () => {
    const { registry } = fixture();
    const stream = registry.get("one");
    const leave = stream.retain();
    stream.receive(event("turn_start", { turn_id: "running" }));
    stream.setDraft("Use the smaller patch");
    vi.mocked(api.postAction).mockResolvedValue({ accepted: true });
    await stream.sendPrompt(stream.getSnapshot().draft);
    expect(api.postAction).toHaveBeenCalledWith("one", "prompt", {
      turn_id: "running",
      text: "Use the smaller patch",
      expedite: false,
    });
    expect(api.sendTurn).not.toHaveBeenCalled();
    expect(stream.getSnapshot().draft).toBe("");
    expect(stream.getSnapshot().state.items[0]).toMatchObject({
      delivery: "queued",
      turnId: "running",
    });
    stream.receive(
      event("runtime_event", {
        turn_id: "running",
        agent_id: "/root",
        event: { name: "react.user.steer", data: { text: "Use the smaller patch" } },
      }),
    );
    expect(stream.getSnapshot().state.items).toHaveLength(1);
    expect(stream.getSnapshot().state.items[0]).toMatchObject({ delivery: "delivered" });
    leave();
    registry.dispose();
  });
  it("preserves rejected feedback and never silently starts another turn", async () => {
    const { registry } = fixture();
    const stream = registry.get("one");
    stream.receive(event("turn_start", { turn_id: "old" }));
    stream.setDraft("Important correction");
    vi.mocked(api.postAction).mockRejectedValue(
      new Error("The turn already ended. Please send again."),
    );
    await expect(stream.sendPrompt(stream.getSnapshot().draft)).rejects.toThrow("already ended");
    expect(stream.getSnapshot().draft).toBe("Important correction");
    expect(stream.getSnapshot().state.items).toEqual([]);
    expect(api.sendTurn).not.toHaveBeenCalled();
    registry.dispose();
  });
  it("preserves edits made while a send is pending", async () => {
    const { registry } = fixture();
    const stream = registry.get("one");
    let accept!: (data: { turn_id: string; status: string }) => void;
    vi.mocked(api.sendTurn).mockReturnValue(
      new Promise((resolve) => {
        accept = resolve;
      }),
    );
    stream.setDraft("Original");
    const send = stream.sendPrompt("Original");
    stream.setDraft("Next message");
    accept({ turn_id: "new", status: "running" });
    await send;
    expect(stream.getSnapshot().draft).toBe("Next message");
    expect(stream.getSnapshot().state.turnId).toBe("new");
    registry.dispose();
  });
  it("targets stop, preserves drafts and ignores stale terminal events", async () => {
    const { registry } = fixture();
    const stream = registry.get("one");
    stream.receive(event("turn_start", { turn_id: "current" }));
    stream.setDraft("Continue later");
    vi.mocked(api.postAction).mockResolvedValue({ accepted: true });
    await stream.stop();
    expect(api.postAction).toHaveBeenCalledWith("one", "cancel", { turn_id: "current" });
    expect(stream.getSnapshot().stopping).toBe(true);
    stream.receive(event("turn_end", { turn_id: "stale" }));
    expect(stream.getSnapshot().state.turnId).toBe("current");
    expect(stream.getSnapshot().stopping).toBe(true);
    stream.receive(event("turn_end", { turn_id: "current", status: "interrupted" }));
    expect(stream.getSnapshot().state.turnId).toBeNull();
    expect(stream.getSnapshot().stopping).toBe(false);
    expect(stream.getSnapshot().draft).toBe("Continue later");
    expect(stream.getSnapshot().state.items.some((item) => item.kind === "final")).toBe(false);
    registry.dispose();
  });

  it.each(["interrupted", "cancelled", "failed"])(
    "finishes a %s turn when its error and end share a runtime sequence",
    async (status) => {
      const { registry } = fixture();
      const stream = registry.get("one");
      stream.receive(event("turn_start", { turn_id: "current", sequence: 10 }, 1));
      stream.receive(
        event(
          "tool_call",
          { turn_id: "current", sequence: 11, tool: "img_gen", tool_call_id: "image" },
          2,
        ),
      );
      stream.setDraft("Continue later");
      stream.quoteReply({ id: "quote", text: "Keep this context" });
      stream.attach({
        root: "output",
        path: "reference.png",
        name: "reference.png",
        type: "file",
        mime: "image/png",
        size_bytes: 10,
        modified_at: 1,
      });
      const { files, quote } = stream.getSnapshot();
      vi.mocked(api.postAction).mockResolvedValue({ accepted: true });
      await stream.stop();

      const terminal = { turn_id: "current", status, sequence: 12 };
      stream.receive(event("error", terminal, 3));
      expect(stream.getSnapshot().stopping).toBe(true);
      expect(stream.getSnapshot().state.turnId).toBe("current");
      stream.receive(event("turn_end", terminal, 4));
      expect(stream.getSnapshot()).toMatchObject({
        stopping: false,
        draft: "Continue later",
        files,
        quote,
        state: { turnId: null, phase: "idle", pending: [] },
      });
      expect(stream.getSnapshot().state.items[0]).toMatchObject({ status: "stopped" });
      expect(stream.turnOutcome("current")).toBe(status);
      expect(stream.activity().running).toBe(false);

      const items = stream.getSnapshot().state.items;
      stream.receive(event("error", terminal, 5));
      stream.receive(event("turn_end", terminal, 6));
      expect(stream.getSnapshot().state.items).toBe(items);
      await stream.stop();
      expect(api.postAction).toHaveBeenCalledTimes(1);

      vi.mocked(api.sendTurn).mockResolvedValue({ turn_id: "next", status: "running" });
      await stream.sendPrompt("Continue later");
      expect(api.sendTurn).toHaveBeenCalledWith("one", expect.any(String), [
        { root: "output", path: "reference.png" },
      ]);
      expect(api.postAction).toHaveBeenCalledTimes(1);
      expect(stream.getSnapshot().state.turnId).toBe("next");
      registry.dispose();
    },
  );
});

it("does not leave feedback queued if completion beats the HTTP acknowledgement", async () => {
  const { registry } = fixture();
  const stream = registry.get("one");
  stream.receive(event("turn_start", { turn_id: "ending" }));
  let accept!: (value: { accepted: boolean }) => void;
  vi.mocked(api.postAction).mockReturnValue(
    new Promise((resolve) => {
      accept = resolve;
    }),
  );
  stream.setDraft("Late feedback");
  const pending = stream.sendPrompt("Late feedback");
  stream.receive(event("turn_end", { turn_id: "ending" }));
  accept({ accepted: true });
  await pending;
  expect(stream.getSnapshot().state.turnId).toBeNull();
  expect(stream.getSnapshot().state.items[0]).toMatchObject({ delivery: "unconfirmed" });
  registry.dispose();
});

it("keeps uploaded files session-local, blocks premature sends and retries only remaining files", async () => {
  const { registry } = fixture();
  const stream = registry.get("uploads");
  const files = [new File(["one"], "one.txt"), new File(["two"], "two.txt")];
  const metadata = (name: string) => ({
    root: "workspace" as const,
    path: `uploads/${name}`,
    name,
    mime: "text/plain",
    type: "file" as const,
    size_bytes: 3,
    modified_at: 1,
  });
  let finish!: (file: ReturnType<typeof metadata>) => void;
  vi.mocked(api.uploadFile).mockReturnValueOnce(
    new Promise((resolve) => {
      finish = resolve;
    }),
  );
  vi.mocked(api.uploadFile).mockRejectedValueOnce(new Error("Connection lost"));
  stream.setDraft("Read these");
  const upload = stream.upload(files);
  expect(stream.getSnapshot().uploading).toBe(2);
  await stream.sendPrompt("Read these");
  expect(api.sendTurn).not.toHaveBeenCalled();
  finish(metadata("one.txt"));
  await expect(upload).rejects.toMatchObject({ message: "Connection lost", remaining: [files[1]] });
  expect(stream.getSnapshot().uploading).toBe(0);
  expect(stream.getSnapshot().error).toBe("Connection lost");
  expect(stream.getSnapshot().files.map((item) => item.file.name)).toEqual(["one.txt"]);
  expect(registry.get("other").getSnapshot().files).toHaveLength(0);
  expect(files).toHaveLength(2);
  vi.mocked(api.uploadFile).mockResolvedValueOnce(metadata("two.txt"));
  await stream.upload([files[1]]);
  expect(stream.getSnapshot().error).toBeNull();
  expect(stream.getSnapshot().files.map((item) => item.file.name)).toEqual(["one.txt", "two.txt"]);
  vi.mocked(api.sendTurn).mockResolvedValue({ turn_id: "uploaded", status: "running" });
  await stream.sendPrompt("Read these");
  expect(api.sendTurn).toHaveBeenCalledWith(
    "uploads",
    expect.stringContaining("morph-file://workspace/uploads/one.txt"),
    [
      { root: "workspace", path: "uploads/one.txt" },
      { root: "workspace", path: "uploads/two.txt" },
    ],
  );
  expect(stream.getSnapshot().files).toHaveLength(0);
  registry.dispose();
});

it("reserves attachment slots during uploads and rejects oversized files before sending bytes", async () => {
  const { registry } = fixture();
  const stream = registry.get("uploads");
  const files = Array.from({ length: 17 }, (_, index) => new File([], `${index}.txt`));
  await expect(stream.upload(files)).rejects.toThrow("16 files");
  const large = new File([], "large.bin");
  Object.defineProperty(large, "size", { value: 64 * 1024 * 1024 + 1 });
  await expect(stream.upload([large])).rejects.toThrow("64 MiB");
  expect(api.uploadFile).not.toHaveBeenCalled();
  expect(stream.getSnapshot().uploading).toBe(0);
  registry.dispose();
});

it("uses run updates for Create queue state and leaves card creation idle", async () => {
  const { registry } = fixture();
  const stream = registry.get("board");
  stream.setDraft("unrelated");
  vi.mocked(api.sendTurn).mockResolvedValueOnce({ turn_id: "brief", status: "running" });
  await stream.submitCanvasIntent("two posters", []);
  const sync = vi.spyOn(stream.canvasWorkflow, "syncRemote").mockResolvedValue();
  const snapshot = stream.canvas.getSnapshot();
  vi.spyOn(stream.canvas, "getSnapshot").mockReturnValue({ ...snapshot, ready: true });
  const before = stream.canvasWorkflow.getSnapshot();
  stream.receive(
    event("tool_result", {
      turn_id: "brief",
      tool: "canvas_apply",
      result: { data: { changes: [{ op: "add_generation", node_id: "poster" }] } },
    }),
  );
  expect(stream.canvasWorkflow.getSnapshot()).toBe(before);
  expect(sync).not.toHaveBeenCalled();
  stream.receive(event("canvas.run.updated", { id: "run" }));
  expect(sync).toHaveBeenCalledOnce();
  expect(stream.getSnapshot().draft).toBe("unrelated");
  registry.dispose();
});
