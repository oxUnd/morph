import { act, fireEvent, render, screen } from "@testing-library/react";
import { describe, expect, it, vi } from "vitest";
import type { PendingInteraction, StreamItem } from "@/lib/stream-reducer";
import { Transcript } from "./transcript";

const request: StreamItem = {
  kind: "tool",
  phase: "call",
  id: "call",
  turnId: "turn",
  tool: "ask_user",
  toolCallId: "question-call",
  args: {},
  status: "running",
  startedAt: 1000,
  endedAt: 1000,
};
const question: PendingInteraction = {
  kind: "ask_user",
  id: "question",
  turnId: "turn",
  receivedAt: 6000,
  data: {
    request_id: "question",
    question: "Which version?",
    choices: ["A", "B"],
    selection_mode: "single",
    min_choices: 1,
    max_choices: 1,
    recommended_indices: [],
  },
};
const marker: StreamItem = {
  kind: "interaction",
  id: "question",
  turnId: "turn",
  label: "Which version?",
  startedAt: 6000,
  endedAt: 6000,
};

function feed(
  items: StreamItem[],
  pending: PendingInteraction[],
  respond = vi.fn().mockResolvedValue(undefined),
) {
  return (
    <Transcript
      items={items}
      turnId="turn"
      working
      pending={pending}
      onInspect={vi.fn()}
      actionBusy={null}
      respond={respond}
      sessionId="session"
    />
  );
}

describe("interactive cards outside collapsed execution", () => {
  it("keeps a question and draft outside the working summary across disclosure and asynchronous result changes", async () => {
    const respond = vi.fn().mockResolvedValue(undefined);
    const view = render(feed([request, marker], [question], respond));
    const process = screen.getByRole("button", { name: /^Execution process: Working/ });
    expect(process.getAttribute("aria-expanded")).toBe("false");
    const prompt = screen.getByText("Which version?");
    expect(prompt.closest("[data-execution-process]")).toBeNull();
    expect(process.compareDocumentPosition(prompt) & Node.DOCUMENT_POSITION_FOLLOWING).toBeTruthy();
    const answer = screen.getByRole("textbox", { name: "Custom answer" }) as HTMLInputElement;
    fireEvent.change(answer, { target: { value: "Use my custom version" } });
    fireEvent.click(process);
    fireEvent.click(process);
    view.rerender(
      feed(
        [
          request,
          marker,
          {
            ...request,
            id: "parallel",
            toolCallId: "parallel",
            tool: "exec",
            phase: "result",
            result: "Parallel work finished",
            status: "done",
          },
        ],
        [question],
        respond,
      ),
    );
    expect(screen.getByRole("textbox", { name: "Custom answer" })).toBe(answer);
    expect(answer.value).toBe("Use my custom version");
    expect(process.getAttribute("aria-expanded")).toBe("false");
    await act(async () => fireEvent.click(screen.getByRole("button", { name: "Send answer" })));
    expect(respond).toHaveBeenCalledWith("question", {
      type: "answer",
      payload: { request_id: "question", answers: ["Use my custom version"] },
    });
  });

  it.each(["tool", "operation"] as const)(
    "keeps %s approval actionable when the process is collapsed",
    async (variant) => {
      const pending: PendingInteraction =
        variant === "tool"
          ? {
              kind: "approval",
              variant,
              id: "approval",
              turnId: "turn",
              receivedAt: 6000,
              message: "Allow access?",
              data: { tool: "exec", args: { command: "git status" } },
            }
          : {
              kind: "approval",
              variant,
              id: "approval",
              turnId: "turn",
              receivedAt: 6000,
              message: "Allow access?",
              data: {
                tool: "exec",
                action: "read",
                target: "/workspace",
                scope: "session",
                reason: "Read the workspace",
              },
            };
      const respond = vi.fn().mockResolvedValue(undefined);
      render(
        feed(
          [
            { ...request, tool: "exec" },
            { ...marker, id: "approval" },
          ],
          [pending],
          respond,
        ),
      );
      const process = screen.getByRole("button", { name: /^Execution process: Working/ });
      const approve = screen.getByRole("button", { name: "Approve once" });
      expect(process.getAttribute("aria-expanded")).toBe("false");
      expect(approve.closest("[data-execution-process]")).toBeNull();
      expect(
        process.compareDocumentPosition(approve) & Node.DOCUMENT_POSITION_FOLLOWING,
      ).toBeTruthy();
      await act(async () => fireEvent.click(approve));
      expect(respond).toHaveBeenCalledWith("approval", {
        type: "approve",
        payload: { request_id: "approval", always: false },
      });
    },
  );
});
