import { useInfiniteQuery } from "@tanstack/react-query";
import { fireEvent, render, screen, within } from "@testing-library/react";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { useSessionStream } from "@/hooks/use-session-stream";
import { FileContext } from "@/lib/file-context";
import { AttachmentUploadError } from "@/lib/message-files";
import { createInitialStreamState, type StreamState, streamReducer } from "@/lib/stream-reducer";
import { ChatView } from "./chat-view";

vi.mock("@/hooks/use-session-stream", () => ({ useSessionStream: vi.fn() }));
vi.mock("@/hooks/use-session-jobs", () => ({
  useSessionJobs: () => ({ jobs: [], count: 0, open: false, setOpen: vi.fn() }),
}));
vi.mock("@/hooks/use-session-agents", () => ({
  useSessionAgents: () => ({
    agents: [],
    visited: [],
    selected: undefined,
    count: 0,
    open: false,
    setOpen: vi.fn(),
  }),
}));
vi.mock("@tanstack/react-query", () => ({
  useInfiniteQuery: vi.fn(),
  useQueryClient: () => ({ invalidateQueries: vi.fn() }),
}));
vi.mock("@/components/files/file-manager-provider", () => ({ FilesButton: () => null }));
vi.mock("@/components/markdown", () => ({
  Markdown: ({ content }: { content: string }) => <div>{content}</div>,
}));

function setStream(state: StreamState) {
  const stream: ReturnType<typeof useSessionStream> = {
    state,
    draft: "",
    files: [],
    quote: null,
    quoteReply: vi.fn(),
    removeQuote: vi.fn(),
    uploading: 0,
    uploadFiles: vi.fn(),
    focusVersion: 0,
    removeFile: vi.fn(),
    removeResource: vi.fn(),
    sending: false,
    stopping: false,
    actionBusy: null,
    error: null,
    actionError: null,
    sendPrompt: vi.fn().mockResolvedValue(undefined),
    setDraft: vi.fn(),
    stop: vi.fn().mockResolvedValue(undefined),
    respond: vi.fn().mockResolvedValue(undefined),
    clearActionError: vi.fn(),
  };
  vi.mocked(useSessionStream).mockReturnValue(stream);
  return stream;
}

function thinking(): StreamState {
  return {
    ...createInitialStreamState(),
    connection: "live",
    phase: "thinking",
    turnId: "turn",
    items: [
      {
        kind: "reasoning",
        id: "reasoning",
        turnId: "turn",
        text: "Thinking text",
        source: "reasoning",
        open: true,
      },
    ],
  };
}

function complete(state: StreamState): StreamState {
  return {
    ...state,
    phase: "idle",
    turnId: null,
    items: [
      ...state.items.map((item) => (item.kind === "reasoning" ? { ...item, open: false } : item)),
      { kind: "final", id: "answer", turnId: "turn", text: "The answer" },
    ],
  };
}

function openProcesses() {
  for (const button of screen.getAllByRole("button", { name: /^Execution process:/ }))
    if (button.getAttribute("aria-expanded") === "false") fireEvent.click(button);
}

describe("execution detail reading", () => {
  beforeEach(() => {
    vi.mocked(useInfiniteQuery).mockReturnValue({
      data: { pages: [{ items: [] }] },
      isPending: false,
      isError: false,
    } as unknown as ReturnType<typeof useInfiniteQuery>);
    vi.stubGlobal(
      "ResizeObserver",
      class {
        observe() {}
        unobserve() {}
        disconnect() {}
      },
    );
    vi.stubGlobal(
      "requestAnimationFrame",
      vi.fn(() => 1),
    );
    vi.stubGlobal("cancelAnimationFrame", vi.fn());
  });
  afterEach(() => vi.unstubAllGlobals());

  it("accepts documents dropped on the conversation without changing or sending the draft", () => {
    const stream = setStream(thinking());
    stream.draft = "Keep this draft";
    render(<ChatView sessionId="session" title="Conversation" />);
    const area = screen.getByRole("region", { name: "Conversation" });
    const file = new File(["document"], "report.pdf", { type: "application/pdf" });
    const dataTransfer = { types: ["Files"], files: [file], items: [] };
    fireEvent.dragEnter(area, { dataTransfer });
    expect(screen.getByText("Drop files to attach")).toBeTruthy();
    fireEvent.drop(screen.getByRole("button", { name: /^Execution process:/ }), { dataTransfer });
    expect(stream.uploadFiles).toHaveBeenCalledExactlyOnceWith([file]);
    expect(stream.sendPrompt).not.toHaveBeenCalled();
    expect(stream.setDraft).not.toHaveBeenCalled();
    expect(screen.getByRole("textbox").textContent).toBe("Keep this draft");
    expect(screen.queryByText("Drop files to attach")).toBeNull();
  });

  it("opens the editor for dropped video and retries only unfinished originals", async () => {
    const stream = setStream(thinking());
    stream.draft = "Keep this draft";
    const video = new File(["video"], "movie.MOV");
    const image = new File(["image"], "photo.png", { type: "image/png" });
    const upload = vi
      .fn()
      .mockRejectedValueOnce(new AttachmentUploadError("Connection lost", [image]))
      .mockResolvedValueOnce(undefined);
    stream.uploadFiles = upload;
    const dialog = HTMLDialogElement.prototype;
    Object.defineProperty(dialog, "showModal", {
      configurable: true,
      value(this: HTMLDialogElement) {
        this.open = true;
      },
    });
    vi.stubGlobal(
      "URL",
      class extends URL {
        static createObjectURL = () => "blob:preview";
        static revokeObjectURL = vi.fn();
      },
    );
    try {
      render(<ChatView sessionId="session" title="Conversation" />);
      fireEvent.drop(screen.getByRole("textbox"), {
        dataTransfer: { types: ["Files"], files: [video, image] },
      });
      expect(screen.getByRole("dialog", { name: video.name })).toBeTruthy();
      expect(await screen.findByRole("button", { name: "Trim video" })).toBeTruthy();
      expect(upload).not.toHaveBeenCalled();
      fireEvent.click(screen.getByRole("button", { name: "Attach all originals" }));
      expect(upload).toHaveBeenCalledExactlyOnceWith([video, image]);
      expect(screen.queryByRole("dialog")).toBeNull();
      fireEvent.click(await screen.findByRole("button", { name: "Retry failed attachments" }));
      expect(upload).toHaveBeenLastCalledWith([image]);
      expect(screen.queryByRole("dialog")).toBeNull();
      expect(stream.sendPrompt).not.toHaveBeenCalled();
      expect(stream.setDraft).not.toHaveBeenCalled();
    } finally {
      Reflect.deleteProperty(dialog, "showModal");
    }
  });

  it("does not upload dropped files in an offline idle conversation", () => {
    const stream = setStream(createInitialStreamState());
    render(<ChatView sessionId="session" title="Conversation" />);
    const area = screen.getByRole("region", { name: "Conversation" });
    const dataTransfer = { types: ["Files"], files: [new File(["x"], "a.txt")], items: [] };
    fireEvent.dragEnter(area, { dataTransfer });
    expect(screen.queryByText("Drop files to attach")).toBeNull();
    expect(fireEvent.drop(area, { dataTransfer })).toBe(false);
    expect(stream.uploadFiles).not.toHaveBeenCalled();
  });

  it("offers retry and discard for dropped uploads without duplicating the session error", async () => {
    const stream = setStream(thinking());
    const first = new File(["first"], "first.txt");
    const second = new File(["second"], "second.txt");
    const upload = vi
      .fn()
      .mockRejectedValueOnce(new AttachmentUploadError("Network interrupted", [second]))
      .mockResolvedValueOnce(undefined)
      .mockRejectedValueOnce(new Error("Network interrupted"));
    stream.uploadFiles = upload;
    render(<ChatView sessionId="session" title="Conversation" />);
    const area = screen.getByRole("region", { name: "Conversation" });
    fireEvent.drop(area, { dataTransfer: { types: ["Files"], files: [first, second] } });
    await screen.findByRole("button", { name: "Retry failed attachments" });
    stream.actionError = "Network interrupted";
    fireEvent.dragEnter(area, { dataTransfer: { types: ["Files"] } });
    expect(screen.getAllByRole("alert")).toHaveLength(1);
    fireEvent.click(screen.getByRole("button", { name: "Retry failed attachments" }));
    expect(upload).toHaveBeenLastCalledWith([second]);
    expect(stream.clearActionError).toHaveBeenCalledOnce();
    stream.actionError = null;
    fireEvent.drop(area, { dataTransfer: { types: ["Files"], files: [second] } });
    await screen.findByRole("button", { name: "Discard failed attachments" });
    fireEvent.click(screen.getByRole("button", { name: "Discard failed attachments" }));
    expect(screen.queryByRole("alert")).toBeNull();
  });

  it("shows working activity once in the feed, in the animated elapsed-time disclosure", () => {
    setStream(thinking());
    const view = render(<ChatView sessionId="session" title="Conversation" />);
    const process = screen.getByRole("button", { name: /^Execution process: Working/ });
    const feed = process.closest(".overflow-y-auto") as HTMLElement;
    expect(within(feed).getAllByText(/^Working/)).toHaveLength(1);
    expect(process.querySelector(".working-label")).not.toBeNull();
    expect(feed.querySelector(".working-dot")).toBeNull();
    expect(process.getAttribute("aria-expanded")).toBe("false");

    setStream(complete(thinking()));
    view.rerender(<ChatView sessionId="session" title="Conversation" />);
    expect(within(feed).queryByText(/^Working/)).toBeNull();
    expect(within(feed).getByText("The answer")).toBeTruthy();
  });

  it("updates the same dedicated plan panel on completion without adding plan records to the feed", () => {
    const state = createInitialStreamState();
    state.plan = {
      selectedPlanId: "plan",
      plans: [
        {
          id: "plan",
          name: "Task plan",
          goal: "",
          steps: [
            { id: 1, description: "Inspect workspace", status: "completed" },
            { id: 2, description: "Apply changes", status: "in_progress" },
          ],
        },
      ],
    };
    state.items = [{ kind: "final", id: "reply", turnId: "turn", text: "Work is underway" }];
    setStream(state);
    const view = render(<ChatView sessionId="session" title="Conversation" />);
    const panel = screen.getByRole("complementary", { name: "Session plan" });
    expect(panel.closest(".overflow-y-auto")).toBeNull();
    const progress = within(panel).getByRole("button", { name: "Plan: 1 of 2 tasks completed" });
    fireEvent.click(progress);
    const completed = streamReducer(state, {
      type: "event",
      eventId: 1,
      event: {
        id: 1,
        type: "runtime_event",
        data: {
          turn_id: "turn",
          event: {
            name: "plan.updated",
            data: {
              kind: "plan_state",
              plans: state.plan.plans.map((plan) => ({
                ...plan,
                steps: plan.steps.map((step) => ({ ...step, status: "completed" })),
              })),
            },
          },
        },
      },
    });
    setStream({
      ...completed,
      items: [
        ...completed.items,
        { kind: "final", id: "later", turnId: "turn", text: "Delivered" },
      ],
    });
    view.rerender(<ChatView sessionId="session" title="Conversation" />);
    expect(screen.getByRole("complementary", { name: "Session plan" })).toBe(panel);
    expect(panel.closest(".overflow-y-auto")).toBeNull();
    expect(screen.queryByRole("complementary", { name: "Completed plan" })).toBeNull();
    expect(screen.queryByRole("button", { name: /^Execution process:/ })).toBeNull();
    expect(completed.items.some((item) => item.kind === "plan")).toBe(true);
    const toggle = within(panel).getByRole("button", { name: "Plan: 2 of 2 tasks completed" });
    expect(toggle.getAttribute("aria-expanded")).toBe("false");
    fireEvent.click(toggle);
    expect(within(panel).getByRole("list", { name: "Plan tasks" })).toBeTruthy();
    setStream(createInitialStreamState());
    view.rerender(<ChatView sessionId="other-session" title="Other conversation" />);
    expect(screen.queryByRole("complementary", { name: "Session plan" })).toBeNull();
    expect(screen.queryByRole("complementary", { name: "Completed plan" })).toBeNull();
  });

  it("displays native plan creation immediately and updates every step without a history refresh", () => {
    let state = streamReducer(createInitialStreamState(), {
      type: "event",
      eventId: 1,
      event: { id: 1, type: "turn_start", data: { turn_id: "turn" } },
    });
    setStream(state);
    const view = render(<ChatView sessionId="session" title="Conversation" />);
    expect(screen.queryByRole("complementary", { name: "Session plan" })).toBeNull();
    const working = screen.getByRole("button", { name: /^Execution process: Working/ });
    let panel: HTMLElement | undefined;
    for (let completed = 0; completed <= 2; completed++) {
      const steps = ["Inspect", "Verify"].map((description, index) => ({
        id: index + 1,
        description,
        status: index < completed ? "completed" : index === completed ? "in_progress" : "pending",
      }));
      const id = completed + 2;
      const command = completed ? "update" : "create";
      state = streamReducer(state, {
        type: "event",
        eventId: id,
        event: {
          id,
          type: "tool_result",
          data: {
            turn_id: "turn",
            tool: "plan",
            tool_call_id: `plan-${completed}`,
            result: JSON.stringify({
              ok: true,
              data: {
                kind: "plan_state",
                command,
                selected_plan_id: "native-plan",
                plans: [{ id: "native-plan", name: "Review", goal: "", steps }],
              },
              ui: { component: "plan", version: "1", summary: { kind: "plan_state", count: 1 } },
              kind: "plan_state",
              command,
              count: 1,
              selected_plan_id: "native-plan",
            }),
          },
        },
      });
      setStream(state);
      view.rerender(<ChatView sessionId="session" title="Conversation" />);
      const current = screen.getByRole("complementary", { name: "Session plan" });
      if (panel) expect(current).toBe(panel);
      panel = current;
      const toggle = within(panel).getByRole("button", {
        name: `Plan: ${completed} of 2 tasks completed`,
      });
      expect(toggle.getAttribute("aria-expanded")).toBe("true");
      const tasks = within(panel).getAllByRole("listitem");
      expect(tasks.filter((task) => task.getAttribute("aria-current") === "step")).toHaveLength(
        completed < 2 ? 1 : 0,
      );
      expect(screen.getByRole("button", { name: /^Execution process: Working/ })).toBe(working);
    }
    state = streamReducer(state, {
      type: "event",
      eventId: 5,
      event: { id: 5, type: "final", data: { turn_id: "turn", text: "Finished" } },
    });
    setStream(state);
    view.rerender(<ChatView sessionId="session" title="Conversation" />);
    expect(screen.getByRole("button", { name: /^Execution process: Working/ })).toBe(working);
    state = streamReducer(state, {
      type: "event",
      eventId: 6,
      event: { id: 6, type: "turn_end", data: { turn_id: "turn" } },
    });
    setStream(state);
    view.rerender(<ChatView sessionId="session" title="Conversation" />);
    expect(screen.queryByRole("button", { name: /^Execution process:/ })).toBeNull();
    expect(screen.getByRole("complementary", { name: "Session plan" })).toBe(panel);
  });

  it("loads earlier history pages without repeating live answers or changing their order", () => {
    const state = createInitialStreamState();
    state.items = [
      { kind: "final", id: "old-live", turnId: "old", text: "Old answer" },
      { kind: "final", id: "recent-live", turnId: "recent", text: "Recent answer" },
    ];
    const recent = {
      id: 110,
      sequence_no: 110,
      role: "assistant",
      turn_id: "recent",
      content: "Recent answer",
    };
    const old = { id: 4, sequence_no: 4, role: "assistant", turn_id: "old", content: "Old answer" };
    const load = vi.fn().mockResolvedValue(undefined);
    const query = {
      data: { pages: [{ items: [recent] }], pageParams: [0] },
      isPending: false,
      isError: false,
      hasNextPage: true,
      isFetchingNextPage: false,
      fetchNextPage: load,
    };
    vi.mocked(useInfiniteQuery).mockReturnValue(
      query as unknown as ReturnType<typeof useInfiniteQuery>,
    );
    setStream(state);
    const view = render(<ChatView sessionId="session" title="Conversation" />);
    expect(screen.getAllByText("Old answer")).toHaveLength(1);
    expect(screen.getAllByText("Recent answer")).toHaveLength(1);
    expect(
      screen.getByText("Old answer").compareDocumentPosition(screen.getByText("Recent answer")) &
        Node.DOCUMENT_POSITION_FOLLOWING,
    ).toBeTruthy();
    fireEvent.click(screen.getByRole("button", { name: "Load earlier messages" }));
    expect(load).toHaveBeenCalledTimes(1);
    vi.mocked(useInfiniteQuery).mockReturnValue({
      ...query,
      isFetchingNextPage: true,
    } as unknown as ReturnType<typeof useInfiniteQuery>);
    view.rerender(<ChatView sessionId="session" title="Conversation" />);
    expect(
      screen.getByRole("button", { name: "Loading earlier messages…" }).getAttribute("disabled"),
    ).not.toBeNull();
    vi.mocked(useInfiniteQuery).mockReturnValue({
      ...query,
      data: { pages: [{ items: [recent] }, { items: [old] }], pageParams: [0, 110] },
      hasNextPage: false,
    } as unknown as ReturnType<typeof useInfiniteQuery>);
    view.rerender(<ChatView sessionId="session" title="Conversation" />);
    expect(screen.queryByRole("button", { name: "Load earlier messages" })).toBeNull();
    expect(screen.getAllByText("Old answer")).toHaveLength(1);
    expect(screen.getAllByText("Recent answer")).toHaveLength(1);
    expect(
      screen.getByText("Old answer").compareDocumentPosition(screen.getByText("Recent answer")) &
        Node.DOCUMENT_POSITION_FOLLOWING,
    ).toBeTruthy();
  });

  it("updates one invocation across feedback without regrouping other messages", () => {
    const state = complete(thinking());
    state.items = [
      {
        kind: "tool",
        phase: "call",
        id: "call",
        turnId: "A",
        tool: "exec",
        toolCallId: "first",
        args: { command: "before" },
        status: "running",
      },
      {
        kind: "user",
        id: "feedback",
        turnId: "B",
        text: "Correction between call and result",
        delivery: "delivered",
        feedback: true,
      },
      {
        kind: "tool",
        phase: "result",
        id: "result",
        turnId: "A",
        tool: "exec",
        toolCallId: "first",
        args: {},
        result: { stdout: "Late result" },
        status: "done",
      },
      { kind: "final", id: "answer-B", turnId: "B", text: "B finished" },
      { kind: "reflection", id: "reflection-A", turnId: "A", text: "A continued" },
    ];
    setStream(state);
    render(<ChatView sessionId="session" title="Conversation" />);
    openProcesses();
    const ordered = [
      screen.getByRole("button", { name: /Run command.*Done/ }),
      screen.getByText("Correction between call and result"),
      screen.getByText("B finished"),
      screen.getAllByRole("button", { name: /^Execution process:/ }).at(-1) as HTMLElement,
    ];
    ordered.slice(0, -1).forEach((element, index) => {
      expect(
        element.compareDocumentPosition(ordered[index + 1] as HTMLElement) &
          Node.DOCUMENT_POSITION_FOLLOWING,
      ).toBeTruthy();
    });
    expect(document.querySelectorAll('[data-tool-call-id="first"]')).toHaveLength(1);
    fireEvent.click(screen.getByRole("button", { name: /Run command.*Done/ }));
    expect(screen.getByText("Late result")).toBeTruthy();
    expect(screen.queryByRole("button", { name: /Execution details/ })).toBeNull();
  });

  it("keeps one inspected tool block as its call gains output, a result and owned files", () => {
    let state = streamReducer(createInitialStreamState(), {
      type: "event",
      eventId: 1,
      event: {
        id: 1,
        type: "tool_call",
        data: {
          turn_id: "turn",
          tool: "exec",
          tool_call_id: "compile",
          args: { command: "compile" },
        },
      },
    });
    const open = vi.fn();
    const content = () => (
      <FileContext value={{ sessionId: "session", visible: false, open, close: vi.fn() }}>
        <ChatView sessionId="session" title="Conversation" />
      </FileContext>
    );
    setStream(state);
    const view = render(content());
    openProcesses();
    const trigger = screen.getByRole("button", { name: /Run command.*Requested/ });
    fireEvent.click(trigger);
    for (const event of [
      {
        id: 2,
        type: "runtime_event",
        data: {
          turn_id: "turn",
          event: { name: "react.user.steer", data: { text: "Keep the compiler settings" } },
        },
      },
      {
        id: 3,
        type: "tool_stream",
        data: { turn_id: "turn", tool: "exec", tool_call_id: "compile", text: "Building" },
      },
      {
        id: 4,
        type: "tool_result",
        data: {
          turn_id: "turn",
          tool: "exec",
          tool_call_id: "compile",
          result: { stdout: "Finished" },
        },
      },
      {
        id: 5,
        type: "artifact_ready",
        data: {
          id: "program",
          turn_id: "turn",
          kind: "file",
          mime: "application/octet-stream",
          filename: "program.bin",
          size_bytes: 10,
          url: "/api/artifacts/program",
          generation: { tool: "exec", tool_call_id: "compile", agent_id: "/root" },
        },
      },
    ])
      state = streamReducer(state, { type: "event", eventId: event.id, event });
    setStream(state);
    view.rerender(content());
    const result = screen.getByRole("button", { name: /Run command.*Done/ });
    expect(result).toBe(trigger);
    expect(result.getAttribute("aria-expanded")).toBe("true");
    expect(document.querySelectorAll('[data-tool-call-id="compile"]')).toHaveLength(1);
    expect(
      result.compareDocumentPosition(screen.getByText("Keep the compiler settings")) &
        Node.DOCUMENT_POSITION_FOLLOWING,
    ).toBeTruthy();
    const card = result.closest("[data-tool-call-id]") as HTMLElement;
    expect(within(card).queryByText("Request")).toBeNull();
    expect(within(card).queryByText("Full result")).toBeNull();
    expect(within(card).getByRole("region", { name: "Result" })).toBeTruthy();
    const files = within(card).getByRole("list", { name: "exec generated files" });
    expect(within(files).getByRole("button", { name: "program.bin" })).toBeTruthy();
    fireEvent.click(within(files).getByRole("button", { name: "program.bin" }));
    expect(open).toHaveBeenCalledWith({ path: "", artifact: "program" });
    fireEvent.click(result);
    expect(result.getAttribute("aria-expanded")).toBe("false");
    expect(within(card).queryByRole("list")).toBeNull();
  });

  it("adds a late artifact to its original invocation instead of the intervening tool", () => {
    const state = createInitialStreamState();
    state.items = [
      {
        kind: "tool",
        phase: "result",
        id: "image",
        turnId: "turn",
        tool: "img_gen",
        toolCallId: "image-call",
        args: {},
        result: {},
        status: "done",
      },
      { kind: "user", id: "feedback", turnId: "turn", text: "Intervening feedback" },
      {
        kind: "tool",
        phase: "result",
        id: "inspect",
        turnId: "turn",
        tool: "img_qa",
        toolCallId: "inspect-call",
        args: {},
        result: {},
        status: "done",
      },
      {
        kind: "artifact",
        id: "artifact",
        turnId: "turn",
        toolCallId: "image-call",
        tool: "img_gen",
        artifact: {
          id: "picture",
          turn_id: "turn",
          kind: "image",
          mime: "image/png",
          filename: "picture.png",
          size_bytes: 10,
          url: "/api/artifacts/picture",
        },
      },
    ];
    setStream(state);
    render(<ChatView sessionId="session" title="Conversation" />);
    openProcesses();
    fireEvent.click(screen.getByRole("button", { name: /Generate image.*Done/ }));
    const files = screen.getByRole("list", { name: "img_gen generated files" });
    expect(files.closest("[data-tool-call-id]")?.getAttribute("data-tool-call-id")).toBe(
      "image-call",
    );
    const other = screen.getByRole("button", { name: /Analyze image.*Done/ });
    expect(
      within(other.closest("[data-tool-call-id]") as HTMLElement).queryByRole("list"),
    ).toBeNull();
  });

  it("preserves distinct identical answers and quotes their stable row identity", () => {
    const state = complete(thinking());
    state.items = [
      { kind: "final", id: "first", turnId: "turn", text: "Same answer" },
      { kind: "final", id: "second", turnId: "turn", text: "Same answer" },
    ];
    setStream(state);
    render(<ChatView sessionId="session" title="Conversation" />);
    expect(screen.getAllByText("Same answer")).toHaveLength(2);
    fireEvent.click(
      screen.getAllByRole("button", { name: "Quote entire response" })[1] as HTMLElement,
    );
    expect(vi.mocked(useSessionStream).mock.results.at(-1)?.value.quoteReply).toHaveBeenCalledWith({
      id: "second",
      text: "Same answer",
    });
  });

  it("keeps the inspected process open on completion with the received reasoning preview", () => {
    const state = thinking();
    setStream(state);
    const view = render(<ChatView sessionId="session" title="Conversation" />);
    const process = screen.getByRole("button", { name: /^Execution process:/ });
    fireEvent.click(process);
    setStream(complete(state));
    view.rerender(<ChatView sessionId="session" title="Conversation" />);
    expect(process.getAttribute("aria-expanded")).toBe("true");
    expect(screen.getByText("Thinking text")).toBeTruthy();
    expect(screen.queryByText("No tool calls.")).toBeNull();
    expect(screen.getByText("The answer")).toBeTruthy();
  });

  it("removes consumed feedback across repeated sends without leaving duplicate queues", () => {
    let state = thinking();
    setStream(state);
    const chat = () => <ChatView sessionId="session" title="Conversation" />;
    const view = render(chat());
    const refresh = () => {
      setStream(state);
      view.rerender(chat());
    };
    const queues = () => screen.queryAllByRole("region", { name: "Pending feedback" });
    let sequence = 0;
    for (const text of ["Third frame", "Fourth frame", "Keep the reference"]) {
      state = streamReducer(state, { type: "user", id: text, text, turnId: "turn" });
      refresh();
      state = streamReducer(state, { type: "accepted", id: text, turnId: "turn", feedback: true });
      refresh();
      expect(queues()).toHaveLength(1);
      expect(within(queues()[0]).getByText(text)).toBeTruthy();
      sequence++;
      state = streamReducer(state, {
        type: "event",
        eventId: sequence,
        event: {
          id: sequence,
          type: "runtime_event",
          data: { turn_id: "turn", event: { name: "react.user.steer", data: { text } } },
        },
      });
      refresh();
      expect(queues()).toHaveLength(0);
      expect(screen.getAllByText(text)).toHaveLength(1);
    }
  });

  it("keeps queued feedback outside server output until it is consumed", () => {
    const state = thinking();
    state.items.push({
      kind: "user",
      id: "queued",
      turnId: "turn",
      text: "Queued correction",
      feedback: true,
      delivery: "queued",
    });
    setStream(state);
    render(<ChatView sessionId="session" title="Conversation" />);
    const pending = screen.getByRole("region", { name: "Pending feedback" });
    expect(within(pending).getByText("Queued correction")).toBeTruthy();
    expect(within(pending).getByText("1 message waiting for this turn")).toBeTruthy();
  });

  it("groups pending bubbles and removes only the confirmed one", () => {
    let state = thinking();
    for (const text of ["First", "Second"]) {
      state.items.push({
        kind: "user",
        id: text,
        turnId: "turn",
        text,
        feedback: true,
        delivery: "queued",
      });
    }
    setStream(state);
    const chat = () => <ChatView sessionId="session" title="Conversation" />;
    const view = render(chat());
    const queue = within(screen.getByRole("region", { name: "Pending feedback" }));
    expect(queue.getAllByRole("listitem").map((row) => row.textContent)).toEqual([
      "First",
      "Second",
    ]);
    const toggle = queue.getByRole("button", { name: "2 messages waiting for this turn" });
    fireEvent.click(toggle);
    state = streamReducer(state, {
      type: "event",
      eventId: 1,
      event: {
        id: 1,
        type: "runtime_event",
        data: { turn_id: "turn", event: { name: "react.user.steer", data: { text: "First" } } },
      },
    });
    setStream(state);
    view.rerender(chat());
    expect(toggle.textContent).toContain("1 message waiting");
    expect(toggle.getAttribute("aria-expanded")).toBe("false");
    fireEvent.click(toggle);
    expect(queue.queryByText("First")).toBeNull();
    expect(queue.getByText("Second")).toBeTruthy();
    expect(screen.getAllByText("First")).toHaveLength(1);
  });

  it("shows ordered feedback with distinct delivery states above the composer", () => {
    const state = thinking();
    for (const delivery of ["unconfirmed", "queued", "sending"] as const) {
      state.items.push({
        kind: "user",
        id: delivery,
        turnId: "turn",
        feedback: true,
        delivery,
        text: `Update ${delivery}`,
      });
    }
    setStream(state);
    render(<ChatView sessionId="session" title="Conversation" />);
    const queue = within(screen.getByRole("region", { name: "Pending feedback" }));
    const toggle = queue.getByRole("button", { name: /3 pending · 1 unconfirmed/ });
    expect(toggle.textContent).toContain("3");
    const rows = queue.getAllByRole("listitem");
    expect(rows.map((row) => row.lastElementChild?.textContent)).toEqual([
      "Turn ended · delivery unconfirmed",
      "Queued for this turn",
      "Sending…",
    ]);
    fireEvent.click(toggle);
    expect(queue.queryByText("Update sending")).toBeNull();
    expect(queue.getByText(/1 unconfirmed/)).toBeTruthy();
    fireEvent.click(toggle);
    expect(queue.getByText("Update sending")).toBeTruthy();
  });

  it("keeps a question at its arrival position before a later parallel result", () => {
    let state = streamReducer(createInitialStreamState(), {
      type: "event",
      eventId: 1,
      event: {
        id: 1,
        type: "ask_user",
        data: {
          turn_id: "turn",
          message: "Need input",
          data: {
            request_id: "question",
            question: "Which version?",
            choices: ["A", "B"],
            selection_mode: "single",
            min_choices: 1,
            max_choices: 1,
            recommended_indices: [],
          },
        },
      },
    });
    state = streamReducer(state, {
      type: "event",
      eventId: 2,
      event: {
        id: 2,
        type: "tool_result",
        data: {
          turn_id: "turn",
          tool: "exec",
          tool_call_id: "parallel",
          result: "Parallel result",
        },
      },
    });
    setStream(state);
    render(<ChatView sessionId="session" title="Conversation" />);
    const question = screen.getByText("Which version?");
    openProcesses();
    const result = screen.getByRole("button", { name: /Run command.*Done/ });
    expect(
      question.compareDocumentPosition(result) & Node.DOCUMENT_POSITION_FOLLOWING,
    ).toBeTruthy();
  });

  it("shows a recovering question outside the collapsed process without collapsing the plan", () => {
    const state = thinking();
    state.plan = {
      plans: [
        {
          id: "plan",
          name: "Task plan",
          goal: "",
          steps: [{ id: 1, description: "Confirm destination", status: "in_progress" }],
        },
      ],
    };
    setStream(state);
    const view = render(<ChatView sessionId="session" title="Conversation" />);
    const tasks = screen.getByRole("list", { name: "Plan tasks" });
    const working = screen.getByRole("button", { name: /^Execution process: Working/ });
    state.phase = "waiting";
    state.pending = [
      {
        kind: "ask_user",
        id: "recovering-question",
        turnId: "turn",
        receivedAt: Date.now(),
        data: {
          request_id: "recovering-question",
          question: "Confirm the destination?",
          choices: [],
          selection_mode: "single",
          min_choices: 1,
          max_choices: 1,
          recommended_indices: [],
        },
      },
    ];
    setStream({ ...state });
    view.rerender(<ChatView sessionId="session" title="Conversation" />);
    expect(screen.getByRole("list", { name: "Plan tasks" })).toBe(tasks);
    expect(screen.getByRole("button", { name: /^Execution process: Working/ })).toBe(working);
    const process = screen.getByRole("button", { name: /^Execution process:/ });
    expect(process.getAttribute("aria-expanded")).toBe("false");
    const prompt = screen.getByText("Confirm the destination?");
    expect(prompt.closest("[data-execution-process]")).toBeNull();
    expect(process.compareDocumentPosition(prompt) & Node.DOCUMENT_POSITION_FOLLOWING).toBeTruthy();
    expect(screen.getByRole("textbox", { name: "Custom answer" })).toBeTruthy();
  });
});
