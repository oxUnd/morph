import { fireEvent, render, screen } from "@testing-library/react";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { useSessionStream } from "@/hooks/use-session-stream";
import { createInitialStreamState, type StreamState } from "@/lib/stream-reducer";
import { ChatView } from "./chat-view";

vi.mock("@/hooks/use-session-stream", () => ({ useSessionStream: vi.fn() }));
vi.mock("@tanstack/react-query", () => ({
  useQuery: () => ({ data: { items: [] }, isPending: false, isError: false }),
  useQueryClient: () => ({ invalidateQueries: vi.fn() }),
}));
vi.mock("@/components/files/file-manager-provider", () => ({ FilesButton: () => null }));
vi.mock("./artifact-card", () => ({
  ArtifactCard: ({ artifact }: { artifact: { id: string } }) => (
    <div data-testid={`artifact-${artifact.id}`} />
  ),
}));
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

  it("groups all execution rows for a turn across artifact cards and renders referenced results once", () => {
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

  it("keeps unreferenced outputs available and does not combine different turns", () => {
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
    expect(screen.getByTestId("artifact-art_unused")).toBeTruthy();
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
