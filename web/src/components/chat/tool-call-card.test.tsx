import { fireEvent, render, screen } from "@testing-library/react";
import { describe, expect, it, vi } from "vitest";
import type { StreamItem } from "@/lib/stream-reducer";
import { ToolCallCard } from "./tool-call-card";

const running: Extract<StreamItem, { kind: "tool" }> = {
  kind: "tool",
  phase: "stream",
  id: "tool",
  turnId: "turn",
  tool: "exec",
  toolCallId: "call",
  args: { command: "work" },
  stream: "First output",
  status: "running",
};

describe("tool output reading", () => {
  it("preserves manually opened output while new output arrives and the tool finishes", () => {
    const inspect = vi.fn();
    const view = render(<ToolCallCard item={running} onInspect={inspect} />);
    fireEvent.click(screen.getByRole("button", { name: /exec.*Running/ }));
    fireEvent.click(screen.getByRole("button", { name: /exec.*Running/ }));
    view.rerender(
      <ToolCallCard
        item={{ ...running, stream: "First output\nSecond output" }}
        onInspect={inspect}
      />,
    );
    expect(screen.getByText(/Second output/).textContent).toBe("First output\nSecond output");
    view.rerender(
      <ToolCallCard
        item={{ ...running, status: "done", result: { stdout: "Final output" } }}
        onInspect={inspect}
      />,
    );
    expect(screen.getByRole("button", { name: /exec.*Done/ }).getAttribute("aria-expanded")).toBe(
      "true",
    );
    expect(screen.getByText("Final output")).toBeTruthy();
  });

  it("still collapses uninspected tool output on successful completion", () => {
    const view = render(<ToolCallCard item={running} onInspect={vi.fn()} />);
    view.rerender(<ToolCallCard item={{ ...running, status: "done" }} onInspect={vi.fn()} />);
    expect(screen.getByRole("button", { name: /exec.*Done/ }).getAttribute("aria-expanded")).toBe(
      "false",
    );
  });
});
