import { act, fireEvent, render, screen, within } from "@testing-library/react";
import { afterEach, describe, expect, it, vi } from "vitest";
import { type ProcessGroup, processRows } from "@/lib/process-presentation";
import type { StreamItem } from "@/lib/stream-reducer";
import { ExecutionProcess } from "./execution-process";

const call: StreamItem = {
  kind: "tool",
  phase: "call",
  id: "call",
  turnId: "turn",
  tool: "exec",
  toolCallId: "first",
  args: { command: "build", secret_parameter: "private-request" },
  status: "running",
  startedAt: 1000,
  endedAt: 1000,
};
const result: StreamItem = {
  ...call,
  id: "result",
  phase: "result",
  status: "done",
  result: { stdout: "Build complete" },
  startedAt: 6000,
  endedAt: 6000,
};
const group = (...items: StreamItem[]) => processRows(items)[0] as ProcessGroup;
afterEach(() => vi.useRealTimers());

describe("execution process disclosure", () => {
  it("previews actual tool progress only while collapsed and resumes with the latest data", () => {
    const props = { onInspect: vi.fn(), renderRecord: () => null, working: true };
    const view = render(<ExecutionProcess {...props} group={group(call)} />);
    const process = screen.getByRole("button", { name: /^Execution process: Working/ });
    const initial = screen.getByRole("region", { name: "Tool activity preview" });
    expect(within(initial).getByText("build").className).toContain("text-muted-foreground");
    expect(initial.textContent).not.toContain("private-request");
    const stream: StreamItem = {
      ...call,
      id: "stream",
      phase: "stream",
      stream: "First line\nLatest output\n",
    };
    view.rerender(<ExecutionProcess {...props} group={group(call, stream)} />);
    const preview = screen.getByRole("region", { name: "Tool activity preview" });
    expect(within(preview).queryByText("First line")).toBeNull();
    expect(within(preview).getByText("Latest output").className).toContain("text-muted-foreground");
    expect(within(preview).getByText("build").className).toContain("text-muted-foreground");
    fireEvent.click(process);
    expect(screen.queryByRole("region", { name: "Tool activity preview" })).toBeNull();
    expect(screen.getByRole("button", { name: /Run command Running/ })).toBeTruthy();
    view.rerender(<ExecutionProcess {...props} group={group(call, stream, result)} />);
    expect(screen.queryByRole("region", { name: "Tool activity preview" })).toBeNull();
    fireEvent.click(process);
    expect(
      within(screen.getByRole("region", { name: "Tool activity preview" })).getByText(
        "Build complete",
      ),
    ).toBeTruthy();
    fireEvent.click(screen.getByRole("button", { name: "Expand tool activity" }));
    expect(screen.queryByRole("region", { name: "Tool activity preview" })).toBeNull();
    expect(process.getAttribute("aria-expanded")).toBe("true");
    fireEvent.click(process);
    view.rerender(
      <ExecutionProcess {...props} working={false} group={group(call, stream, result)} />,
    );
    expect(screen.queryByRole("region", { name: "Tool activity preview" })).toBeNull();
    expect(screen.getByRole("button", { name: "Execution process: Took 5s" })).toBe(process);
  });

  it("defaults both layers closed, updates one async call, and preserves inspection through outer collapse", () => {
    const inspect = vi.fn();
    const props = { onInspect: inspect, renderRecord: () => null, working: false };
    const view = render(<ExecutionProcess {...props} group={group(call)} />);
    const process = screen.getByRole("button", { name: "Execution process: Took 0s" });
    expect(screen.queryByRole("button", { name: /Run command/ })).toBeNull();
    fireEvent.click(process);
    const row = screen.getByRole("button", { name: /Run command Requested/ });
    expect(row.getAttribute("aria-expanded")).toBe("false");
    fireEvent.click(row);
    expect(screen.getByText("Waiting for tool output…")).toBeTruthy();
    const other = { ...call, id: "other", toolCallId: "second" };
    view.rerender(
      <ExecutionProcess
        {...props}
        group={group(call, other, { ...result, toolCallId: "second", id: "second-result" }, result)}
      />,
    );
    expect(screen.getAllByRole("button", { name: /Run command Done/ })).toHaveLength(2);
    expect(screen.getAllByRole("button", { name: /Run command Done/ })[0]).toBe(row);
    expect(screen.getByText("Build complete")).toBeTruthy();
    expect(screen.queryByText(/private-request/)).toBeNull();
    expect(screen.queryByText("Request")).toBeNull();
    expect(screen.queryByText("Full result")).toBeNull();
    fireEvent.click(process);
    expect(screen.queryByRole("button", { name: /Run command/ })).toBeNull();
    fireEvent.click(process);
    expect(screen.getAllByRole("button", { name: /Run command Done/ })[0]).toBe(row);
    expect(row.getAttribute("aria-expanded")).toBe("true");
  });

  it("ticks while active and freezes on completion without reopening either disclosure", () => {
    vi.useFakeTimers();
    vi.setSystemTime(3000);
    const props = { onInspect: vi.fn(), renderRecord: () => null };
    const view = render(<ExecutionProcess {...props} working group={group(call)} />);
    const process = screen.getByRole("button", { name: "Execution process: Working 2s" });
    expect(process.querySelector(".working-label")).not.toBeNull();
    act(() => vi.advanceTimersByTime(3000));
    expect(process.textContent).toBe("Working 5s");
    view.rerender(<ExecutionProcess {...props} working={false} group={group(call, result)} />);
    expect(process.textContent).toBe("Took 5s");
    expect(process.querySelector(".working-label")).toBeNull();
    expect(process.getAttribute("aria-expanded")).toBe("false");
    act(() => vi.advanceTimersByTime(60000));
    expect(process.textContent).toBe("Took 5s");
    expect(screen.queryByText("Build complete")).toBeNull();
  });

  it("filters plan calls and completion records from the feed without changing their data or timing", () => {
    const planCall = { ...call, id: "plan-call", tool: "update_plan", toolCallId: "plan" };
    const planResult = {
      ...result,
      id: "plan-result",
      tool: "update_plan",
      toolCallId: "plan",
      result: "Plan updated",
    };
    const completion: StreamItem = {
      kind: "plan",
      id: "completed",
      turnId: "turn",
      plan: {
        id: "plan",
        name: "Task plan",
        goal: "",
        steps: [{ id: 1, description: "Build", status: "completed" }],
      },
    };
    const items = [planCall, call, planResult, result, completion];
    const original = structuredClone(items);
    const renderRecord = vi.fn(() => null);
    const view = render(
      <ExecutionProcess
        working={false}
        group={group(...items)}
        onInspect={vi.fn()}
        renderRecord={renderRecord}
      />,
    );
    fireEvent.click(screen.getByRole("button", { name: "Execution process: Took 5s" }));
    expect(screen.getByRole("button", { name: /Run command Done/ })).toBeTruthy();
    expect(screen.queryByText("update_plan")).toBeNull();
    expect(screen.queryByText("Plan updated")).toBeNull();
    expect(renderRecord).not.toHaveBeenCalled();
    expect(items).toEqual(original);
    view.rerender(
      <ExecutionProcess
        working={false}
        group={group(planCall, planResult, completion)}
        onInspect={vi.fn()}
        renderRecord={renderRecord}
      />,
    );
    expect(screen.queryByRole("button", { name: /^Execution process:/ })).toBeNull();
  });

  it("keeps the same working disclosure and timer when plan records appear before other tools", () => {
    vi.useFakeTimers();
    vi.setSystemTime(3000);
    const reasoning: StreamItem = {
      kind: "reasoning",
      id: "reasoning",
      turnId: "turn",
      source: "reasoning",
      text: "Make a plan",
      open: true,
      startedAt: 1000,
    };
    const props = { working: true, onInspect: vi.fn(), renderRecord: () => null };
    const view = render(<ExecutionProcess {...props} group={group(reasoning)} />);
    const process = screen.getByRole("button", { name: "Execution process: Working 2s" });
    const planCall = { ...call, id: "plan-call", tool: "plan", toolCallId: "plan" };
    const planResult = { ...result, id: "plan-result", tool: "plan", toolCallId: "plan" };
    for (const items of [
      [reasoning, planCall],
      [reasoning, planCall, planResult],
    ]) {
      view.rerender(<ExecutionProcess {...props} group={group(...items)} />);
      expect(screen.getByRole("button", { name: /^Execution process: Working/ })).toBe(process);
      expect(process.querySelector(".working-label")).not.toBeNull();
    }
    act(() => vi.advanceTimersByTime(4000));
    expect(process.textContent).toBe("Working 6s");
    view.rerender(
      <ExecutionProcess {...props} group={group(reasoning, planCall, planResult, call)} />,
    );
    expect(screen.getByRole("button", { name: /^Execution process: Working/ })).toBe(process);
    fireEvent.click(process);
    expect(screen.getByRole("button", { name: /Run command Requested/ })).toBeTruthy();
    expect(screen.queryByText("plan")).toBeNull();
  });
});
