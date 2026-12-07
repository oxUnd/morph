import { useInfiniteQuery } from "@tanstack/react-query";
import { fireEvent, render, screen, within } from "@testing-library/react";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { useSessionStream } from "@/hooks/use-session-stream";
import { createInitialStreamState, type StreamState, streamReducer } from "@/lib/stream-reducer";
import { ChatView } from "./chat-view";

vi.mock("@/hooks/use-session-stream", () => ({ useSessionStream: vi.fn() }));
vi.mock("@tanstack/react-query", () => ({
  useInfiniteQuery: vi.fn(),
  useQueryClient: () => ({ invalidateQueries: vi.fn() }),
}));
vi.mock("@/components/files/file-manager-provider", () => ({ FilesButton: () => null }));
vi.mock("@/components/markdown", () => ({
  Markdown: ({ content }: { content: string }) => <div>{content}</div>,
}));

function setStream(state: StreamState) {
  vi.mocked(useSessionStream).mockReturnValue({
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
  });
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

  it("renders every row in server order without execution groups", () => {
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
    expect(screen.queryByRole("region", { name: "Execution process" })).toBeNull();
    const ordered = [
      screen.getByRole("button", { name: /exec.*Call/ }),
      screen.getByText("Correction between call and result"),
      screen.getByRole("button", { name: /exec.*Result/ }),
      screen.getByText("B finished"),
      screen.getByText("A continued"),
    ];
    ordered.slice(0, -1).forEach((element, index) => {
      expect(
        element.compareDocumentPosition(ordered[index + 1] as HTMLElement) &
          Node.DOCUMENT_POSITION_FOLLOWING,
      ).toBeTruthy();
    });
    fireEvent.click(screen.getByRole("button", { name: /exec.*Result/ }));
    expect(screen.getByText("Late result")).toBeTruthy();
    expect(screen.queryByRole("button", { name: /Execution details/ })).toBeNull();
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

  it("keeps inspected reasoning open after completion without a process wrapper", () => {
    const state = thinking();
    setStream(state);
    const view = render(<ChatView sessionId="session" title="Conversation" />);
    fireEvent.click(screen.getByRole("button", { name: "Reasoning In progress" }));
    setStream(complete(state));
    view.rerender(<ChatView sessionId="session" title="Conversation" />);
    expect(screen.getByRole("region", { name: "Reasoning text" }).textContent).toBe(
      "Thinking text",
    );
    expect(screen.getByText("The answer")).toBeTruthy();
    expect(screen.queryByRole("region", { name: "Execution process" })).toBeNull();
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
    expect(within(pending).getByText("Queued for this turn")).toBeTruthy();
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
    const result = screen.getByRole("button", { name: /exec.*Result/ });
    expect(
      question.compareDocumentPosition(result) & Node.DOCUMENT_POSITION_FOLLOWING,
    ).toBeTruthy();
  });
});
