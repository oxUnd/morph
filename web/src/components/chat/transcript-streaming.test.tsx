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
    push("react.reasoning.delta", "Private reasoning");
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
      expect(screen.queryByText("Private reasoning")).toBeNull();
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
    expect(screen.queryByText("Private reasoning")).toBeNull();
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
