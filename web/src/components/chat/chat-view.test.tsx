import { useInfiniteQuery } from "@tanstack/react-query";
import { fireEvent, render, screen, within } from "@testing-library/react";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { useSessionStream } from "@/hooks/use-session-stream";
import { createInitialStreamState, type StreamState } from "@/lib/stream-reducer";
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

  it("labels active work consistently and stops the working indicator while waiting", () => {
    const state = thinking();
    setStream(state);
    const view = render(<ChatView sessionId="session" title="Conversation" />);
    expect(screen.queryByText("Thinking")).toBeNull();
    expect(screen.getAllByText("Working")).toHaveLength(3);
    setStream({
      ...state,
      phase: "waiting",
      pending: [
        {
          kind: "ask_user",
          id: "question",
          turnId: "turn",
          receivedAt: 1,
          data: {
            request_id: "question",
            question: "Which one?",
            choices: ["A", "B"],
            selection_mode: "single",
            min_choices: 1,
            max_choices: 1,
            recommended_indices: [],
          },
        },
      ],
    });
    view.rerender(<ChatView sessionId="session" title="Conversation" />);
    expect(screen.queryByText("Working")).toBeNull();
    expect(screen.getAllByText("Waiting for you")).toHaveLength(2);
    expect(screen.getByRole("button", { name: "Reasoning" })).toBeTruthy();
  });

  it("keeps consecutive execution rows together and renders referenced results once", () => {
    const state = complete(thinking());
    state.items = [
      { kind: "user", id: "prompt", turnId: "turn", text: "Create an image" },
      ...thinking().items.map((item) =>
        item.kind === "reasoning" ? { ...item, open: false } : item,
      ),
      {
        kind: "artifact",
        id: "generated",
        turnId: "turn",
        artifact: {
          id: "art_result",
          kind: "image",
          mime: "image/png",
          filename: "result.png",
          size_bytes: 4,
          url: "/api/artifacts/art_result",
          turn_id: "turn",
        },
      },
      {
        kind: "tool",
        id: "inspect",
        toolCallId: "inspect-call",
        turnId: "turn",
        tool: "img_info",
        args: {},
        status: "done",
      },
      {
        kind: "artifact",
        id: "initial",
        turnId: "turn",
        artifact: {
          id: "art_initial",
          kind: "image",
          mime: "image/png",
          filename: "initial.png",
          size_bytes: 4,
          url: "/api/artifacts/art_initial",
          turn_id: "turn",
        },
      },
      {
        kind: "final",
        id: "answer",
        turnId: "turn",
        text: "Here is the result.\n\n![Result](/api/artifacts/art_result)\n\n[Initial image](morph-file://output/initial.png)",
      },
    ];
    setStream(state);
    render(<ChatView sessionId="session" title="Conversation" />);
    expect(screen.getAllByRole("region", { name: "Execution process" })).toHaveLength(1);
    expect(screen.queryByTestId("artifact-art_result")).toBeNull();
    expect(screen.queryByTestId("artifact-art_initial")).toBeNull();
    fireEvent.click(screen.getByRole("button", { name: /Execution details/ }));
    expect(screen.getByRole("button", { name: "result.png" })).toBeTruthy();
    expect(screen.getByRole("button", { name: /img_info.*Done/ })).toBeTruthy();
    fireEvent.click(screen.getByRole("button", { name: "Quote entire response" }));
    expect(vi.mocked(useSessionStream).mock.results.at(-1)?.value.quoteReply).toHaveBeenCalledWith({
      id: "turn:0",
      text: "Here is the result.\n\n![Result](/api/artifacts/art_result)\n\n[Initial image](morph-file://output/initial.png)",
    });
  });

  it("keeps intermediate outputs as process links and does not combine different turns", () => {
    const state = complete(thinking());
    state.items.splice(1, 0, {
      kind: "artifact",
      id: "generated",
      turnId: "turn",
      artifact: {
        id: "art_unused",
        kind: "image",
        mime: "image/png",
        filename: "unused.png",
        size_bytes: 4,
        url: "/api/artifacts/art_unused",
        turn_id: "turn",
      },
    });
    state.items.push({
      kind: "reasoning",
      id: "next",
      turnId: "next",
      text: "Another turn",
      source: "reasoning",
      open: false,
    });
    setStream(state);
    render(<ChatView sessionId="session" title="Conversation" />);
    expect(screen.getAllByRole("region", { name: "Execution process" })).toHaveLength(2);
    expect(screen.queryByTestId("artifact-art_unused")).toBeNull();
    for (const process of screen.getAllByRole("region", { name: "Execution process" })) {
      const trigger = within(process).getByRole("button", { name: /Execution details/ });
      fireEvent.click(trigger);
    }
    expect(screen.getByRole("button", { name: "unused.png" })).toBeTruthy();
    expect(screen.queryByRole("button", { name: "Preview" })).toBeNull();
  });

  it("keeps consumed feedback between the preceding and following tool calls", () => {
    const state = thinking();
    state.items = [
      {
        kind: "tool",
        id: "before",
        turnId: "turn",
        tool: "img_gen",
        toolCallId: "image",
        args: {},
        status: "error",
      },
      {
        kind: "user",
        id: "feedback",
        turnId: "turn",
        text: "Use my revised prompt",
        feedback: true,
        delivery: "delivered",
      },
      {
        kind: "tool",
        id: "after",
        turnId: "turn",
        tool: "vid_gen",
        toolCallId: "video",
        args: {},
        status: "running",
      },
    ];
    setStream(state);
    render(<ChatView sessionId="session" title="Conversation" />);
    const processes = screen.getAllByRole("region", { name: "Execution process" });
    expect(processes).toHaveLength(2);
    const before = processes[0] as HTMLElement;
    const after = processes[1] as HTMLElement;
    const feedback = screen.getByText("Use my revised prompt");
    expect(
      before.compareDocumentPosition(feedback) & Node.DOCUMENT_POSITION_FOLLOWING,
    ).toBeTruthy();
    expect(feedback.compareDocumentPosition(after) & Node.DOCUMENT_POSITION_FOLLOWING).toBeTruthy();
    expect(within(before).queryByText("Working")).toBeNull();
    expect(within(before).getByRole("button", { name: /img_gen/ })).toBeTruthy();
    expect(within(before).queryByRole("button", { name: /vid_gen/ })).toBeNull();
    expect(within(after).getByRole("button", { name: /vid_gen/ })).toBeTruthy();
    expect(screen.getByText("Added to model context")).toBeTruthy();
  });

  it("keeps unconsumed feedback beside the composer and intermediate images in the process", () => {
    const state = thinking();
    state.items.push(
      {
        kind: "user",
        id: "queued",
        turnId: "turn",
        text: "Queued correction",
        feedback: true,
        delivery: "queued",
      },
      {
        kind: "artifact",
        id: "intermediate",
        turnId: "turn",
        artifact: {
          id: "art_intermediate",
          turn_id: "turn",
          kind: "image",
          mime: "image/png",
          filename: "intermediate.png",
          size_bytes: 4,
          url: "/api/artifacts/art_intermediate",
        },
      },
    );
    setStream(state);
    render(<ChatView sessionId="session" title="Conversation" />);
    const process = screen.getByRole("region", { name: "Execution process" });
    expect(within(process).queryByText("Queued correction")).toBeNull();
    expect(within(process).getByRole("button", { name: "intermediate.png" })).toBeTruthy();
    const pending = screen.getByRole("region", { name: "Pending feedback" });
    expect(within(pending).getByText("Queued correction")).toBeTruthy();
    expect(within(pending).getByText("Queued for this turn")).toBeTruthy();
    expect(screen.queryByRole("button", { name: "Preview" })).toBeNull();
  });

  it("keeps inspected reasoning open when execution finishes", () => {
    const state = thinking();
    setStream(state);
    const view = render(<ChatView sessionId="session" title="Conversation" />);
    fireEvent.click(screen.getByRole("button", { name: "Reasoning In progress" }));
    expect(screen.getByRole("region", { name: "Reasoning text" })).toBeTruthy();
    expect(screen.queryByRole("button", { name: "Latest messages" })).toBeNull();
    setStream(complete(state));
    view.rerender(<ChatView sessionId="session" title="Conversation" />);
    expect(screen.getByRole("region", { name: "Reasoning text" }).textContent).toBe(
      "Thinking text",
    );
    expect(
      screen.getByRole("button", { name: "Execution details" }).getAttribute("aria-expanded"),
    ).toBe("true");
    expect(screen.getByText("The answer")).toBeTruthy();
  });

  it("still collapses uninspected execution details on completion", () => {
    const state = thinking();
    setStream(state);
    const view = render(<ChatView sessionId="session" title="Conversation" />);
    setStream(complete(state));
    view.rerender(<ChatView sessionId="session" title="Conversation" />);
    expect(
      screen.getByRole("button", { name: "Execution details" }).getAttribute("aria-expanded"),
    ).toBe("false");
    expect(screen.queryByRole("button", { name: "Reasoning" })).toBeNull();
    expect(screen.getByText("The answer")).toBeTruthy();
  });
});
