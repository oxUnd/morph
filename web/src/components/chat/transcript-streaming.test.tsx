import { fireEvent, render, screen } from "@testing-library/react";
import { expect, it, vi } from "vitest";
import { reduceAgentEvent } from "@/lib/agent-stream";
import { createInitialStreamState, streamReducer } from "@/lib/stream-reducer";
import { Transcript } from "./transcript";

it.each(["main", "child"] as const)(
  "renders %s answer chunks immediately outside the collapsed process and completes the same reply",
  (scope) => {
    let state = createInitialStreamState();
    let sequence = 0;
    const push = (name: string, text = "") => {
      sequence += 1;
      if (scope === "child")
        state = reduceAgentEvent(
          state,
          {
            name,
            phase: name === "react.turn.end" ? "end" : "delta",
            turn_id: "turn",
            data: { text, agent_id: "/root/reader", agent_event_sequence: sequence },
          },
          "/root/reader",
        );
      else
        state = streamReducer(state, {
          type: "event",
          eventId: sequence,
          event: {
            id: sequence,
            type:
              name === "react.turn.begin"
                ? "turn_start"
                : name === "react.turn.end"
                  ? "turn_end"
                  : name === "react.reasoning.delta"
                    ? "reasoning"
                    : name === "react.final"
                      ? "final"
                      : "thought",
            data: { turn_id: "turn", text },
          },
        });
    };
    const feed = () => (
      <Transcript
        items={state.items}
        turnId={state.turnId}
        working={!!state.turnId}
        pending={[]}
        onInspect={vi.fn()}
        actionBusy={null}
        respond={vi.fn()}
        sessionId="session"
      />
    );
    push("react.turn.begin");
    push("react.reasoning.delta", "Model reasoning");
    const view = render(feed());
    const process = screen.getByRole("button", { name: /^Execution process: Working/ });
    let reply: HTMLElement | null = null;
    let text = "";
    for (const chunk of ["First", " paragraph", "."]) {
      text += chunk;
      push("react.content.delta", chunk);
      view.rerender(feed());
      const current = screen.getByText(text).closest("article");
      expect(current).not.toBeNull();
      expect(current?.closest("[data-execution-process]")).toBeNull();
      if (reply) expect(current).toBe(reply);
      reply = current;
      expect(screen.getByRole("button", { name: /^Execution process: Working/ })).toBe(process);
      expect(process.getAttribute("aria-expanded")).toBe("false");
      expect(screen.getByText("Model reasoning").closest("[hidden]")).not.toBeNull();
    }
    push("react.final", text);
    view.rerender(feed());
    expect(screen.getAllByText(text)).toHaveLength(1);
    expect(screen.getByText(text).closest("article")).toBe(reply);
    push("react.turn.end");
    view.rerender(feed());
    expect(screen.getByText(text).closest("article")).toBe(reply);
    expect(screen.queryByRole("button", { name: /^Execution process: Working/ })).toBeNull();
    fireEvent.click(process);
    expect(screen.getByText("Model reasoning").closest("[hidden]")).toBeNull();
  },
);

it("keeps received answer text visible if execution stops before a final response", () => {
  const item = {
    kind: "reasoning" as const,
    source: "thought" as const,
    id: "partial",
    turnId: "turn",
    open: false,
    text: "Received partial answer",
  };
  render(
    <Transcript
      items={[item]}
      turnId={null}
      working={false}
      pending={[]}
      onInspect={vi.fn()}
      actionBusy={null}
      respond={vi.fn()}
      sessionId="session"
    />,
  );
  expect(screen.getByText(item.text).closest("[data-execution-process]")).toBeNull();
});

it("interleaves one-line process notes and tool calls in delivery order", () => {
  render(
    <Transcript
      sessionId="session"
      items={[
        {
          kind: "reasoning",
          id: "r",
          source: "reasoning",
          turnId: "t",
          text: "Check inputs",
          open: false,
          callAnchor: "c",
        },
        {
          kind: "reasoning",
          id: "t",
          source: "thought",
          turnId: "t",
          text: "Reading files",
          open: false,
          callAnchor: "c",
        },
        {
          kind: "tool",
          id: "c",
          phase: "call",
          toolCallId: "c",
          tool: "exec",
          args: { command: "ls" },
          turnId: "t",
          status: "running",
        },
        { kind: "reflection", id: "f", turnId: "t", text: "Try a different file" },
      ]}
      turnId={null}
      working={false}
      pending={[]}
      onInspect={vi.fn()}
      actionBusy={null}
      respond={vi.fn()}
    />,
  );
  fireEvent.click(screen.getByRole("button", { name: /^Execution process:/ }));
  const rows = [
    screen.getByText("Check inputs"),
    screen.getByText("Reading files"),
    screen.getByRole("button", { name: /Run command/ }),
    screen.getByText("Try a different file"),
  ];
  for (const [index, row] of rows.entries()) {
    expect(row.closest("[hidden]")).toBeNull();
    const next = rows[index + 1];
    if (next)
      expect(row.compareDocumentPosition(next) & Node.DOCUMENT_POSITION_FOLLOWING).toBeTruthy();
  }
});
