import { fireEvent, render, screen } from "@testing-library/react";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { useSessionStream } from "@/hooks/use-session-stream";
import { createInitialStreamState, type StreamState } from "@/lib/stream-reducer";
import { ChatView } from "./chat-view";

vi.mock("@/hooks/use-session-stream", () => ({ useSessionStream: vi.fn() }));
vi.mock("@tanstack/react-query", () => ({
  useQuery: () => ({ data: { items: [] }, isPending: false, isError: false }),
}));
vi.mock("@/components/files/file-manager-provider", () => ({ FilesButton: () => null }));

function setStream(state: StreamState) {
  vi.mocked(useSessionStream).mockReturnValue({
    state,
    draft: "",
    files: [],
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

  it("keeps inspected reasoning open when execution finishes", () => {
    const state = thinking();
    setStream(state);
    const view = render(<ChatView sessionId="session" title="Conversation" />);
    fireEvent.click(screen.getByRole("button", { name: "Reasoning In progress" }));
    expect(screen.getByRole("region", { name: "Reasoning text" })).toBeTruthy();
    expect(screen.getByRole("button", { name: "Latest messages" })).toBeTruthy();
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
