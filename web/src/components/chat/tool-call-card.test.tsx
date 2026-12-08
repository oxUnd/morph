import { fireEvent, render, screen, within } from "@testing-library/react";
import { describe, expect, it, vi } from "vitest";
import { type ToolItem, type ToolRun, toolRows } from "@/lib/tool-presentation";
import { ToolCallCard } from "./tool-call-card";

const request: ToolItem = {
  kind: "tool",
  phase: "call",
  id: "request",
  turnId: "turn",
  tool: "exec",
  toolCallId: "call",
  args: { command: "work" },
  status: "running",
};
const stream: ToolItem = {
  ...request,
  phase: "stream",
  id: "stream",
  args: {},
  stream: "First output\n",
};
const result: ToolItem = {
  ...request,
  phase: "result",
  id: "result",
  args: {},
  status: "done",
  result: { stdout: "Final output" },
};
function run(...events: ToolItem[]) {
  return toolRows(events)[0] as ToolRun;
}

describe("tool invocation card", () => {
  it("keeps the same trigger and manually opened contents throughout the lifecycle", () => {
    const inspect = vi.fn();
    const view = render(<ToolCallCard run={run(request)} onInspect={inspect} />);
    const trigger = screen.getByRole("button", { name: /exec Requested/ });
    fireEvent.click(trigger);
    expect(screen.getByText("Waiting for tool output…")).toBeTruthy();
    const argumentsDetails = screen.getByText("Request", { selector: "summary" });
    fireEvent.click(argumentsDetails);
    view.rerender(<ToolCallCard run={run(request, stream)} onInspect={inspect} />);
    expect(screen.getByRole("button", { name: /exec Running/ })).toBe(trigger);
    expect(screen.getByText("First output")).toBeTruthy();
    view.rerender(<ToolCallCard run={run(request, stream, result)} onInspect={inspect} />);
    expect(screen.getByRole("button", { name: /exec Done/ })).toBe(trigger);
    expect(trigger.getAttribute("aria-expanded")).toBe("true");
    expect(argumentsDetails).toBe(screen.getByText("Request", { selector: "summary" }));
    expect(screen.getByText("First output")).toBeTruthy();
    expect(screen.getByText("Final output")).toBeTruthy();
    const order = [
      argumentsDetails,
      screen.getByText("Process"),
      screen.getByText("Result", { selector: "span" }),
    ];
    order.slice(0, -1).forEach((element, index) => {
      expect(
        element.compareDocumentPosition(order[index + 1] as HTMLElement) &
          Node.DOCUMENT_POSITION_FOLLOWING,
      ).toBeTruthy();
    });
    expect(inspect).toHaveBeenCalledOnce();
  });

  it("collapses uninspected output when the invocation completes", () => {
    const view = render(<ToolCallCard run={run(request, stream)} onInspect={vi.fn()} />);
    expect(screen.getByRole("button", { name: /exec Running/ }).getAttribute("aria-expanded")).toBe(
      "true",
    );
    view.rerender(<ToolCallCard run={run(request, stream, result)} onInspect={vi.fn()} />);
    expect(screen.getByRole("button", { name: /exec Done/ }).getAttribute("aria-expanded")).toBe(
      "false",
    );
  });

  it("retains a manual collapse when subsequent progress and a failure arrive", () => {
    const view = render(<ToolCallCard run={run(request, stream)} onInspect={vi.fn()} />);
    fireEvent.click(screen.getByRole("button", { name: /exec Running/ }));
    view.rerender(
      <ToolCallCard
        run={run(request, stream, { ...result, status: "error" })}
        onInspect={vi.fn()}
      />,
    );
    expect(screen.getByRole("button", { name: /exec Failed/ }).getAttribute("aria-expanded")).toBe(
      "false",
    );
  });

  it("joins progress chunks once and gives the terminal result precedence over late progress", () => {
    render(
      <ToolCallCard
        run={run(request, stream, result, { ...stream, id: "late", stream: "Second output" })}
        onInspect={vi.fn()}
      />,
    );
    fireEvent.click(screen.getByRole("button", { name: /exec Done/ }));
    expect(screen.getByText(/Second output/).textContent).toBe("First output\nSecond output");
    expect(screen.getAllByText("Process", { selector: "span" })).toHaveLength(1);
    expect(screen.getByText("Final output")).toBeTruthy();
  });

  it("opens failures, preserves structured results and does not invent a missing request", () => {
    render(
      <ToolCallCard
        run={run({ ...result, status: "error", result: { ok: false, files: ["log.txt"] } })}
        onInspect={vi.fn()}
      />,
    );
    const card = screen
      .getByRole("button", { name: /exec Failed/ })
      .closest("[data-tool-call-id]") as HTMLElement;
    expect(within(card).queryByRole("region", { name: "Request" })).toBeNull();
    expect(within(card).getAllByText(/log.txt/)[0]?.textContent).toContain('"files"');
    expect(within(card).getByText("Full result", { selector: "summary" })).toBeTruthy();
  });

  it("shows stopped invocations without presenting a fabricated result", () => {
    render(<ToolCallCard run={run({ ...request, status: "stopped" })} onInspect={vi.fn()} />);
    fireEvent.click(screen.getByRole("button", { name: /exec Stopped/ }));
    expect(screen.getByText("Tool stopped before a result was received.")).toBeTruthy();
    expect(screen.queryByRole("region", { name: "Result" })).toBeNull();
  });
});
