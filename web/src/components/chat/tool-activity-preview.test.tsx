import { act, render, screen } from "@testing-library/react";
import { afterEach, describe, expect, it, vi } from "vitest";
import type { ToolActivity } from "@/lib/tool-activity";
import { ToolActivityPreview } from "./tool-activity-preview";

const activity: ToolActivity = {
  id: "call",
  name: "Run command",
  detail: "npm run build for a very long command",
  output: "",
  status: "running",
  additionalRunning: 0,
};
afterEach(() => vi.useRealTimers());

describe("tool activity block replacement", () => {
  it.each([
    ["running", "Running"],
    ["done", "Done"],
    ["error", "Failed"],
    ["stopped", "Stopped"],
  ] as const)("shows the actual %s state next to the tool name", (status, label) => {
    render(<ToolActivityPreview now={0} activity={{ ...activity, status }} onExpand={vi.fn()} />);
    expect(screen.getByRole("status").textContent).toBe(label);
    expect(screen.getByText("Run command")).toBeTruthy();
  });

  it("keeps one tool block still while output, new lines and its result update in place", () => {
    vi.useFakeTimers();
    const props = { now: 3000, onExpand: vi.fn() };
    const view = render(<ToolActivityPreview {...props} activity={activity} />);
    const block = screen.getByText(activity.detail).parentElement;
    for (const output of ["Compiling", "Compiling 50%", "Running tests", "Build complete"]) {
      view.rerender(<ToolActivityPreview {...props} activity={{ ...activity, output }} />);
      expect(screen.getByText(output).parentElement).toBe(block);
      expect(view.container.querySelector(".tool-activity-enter, .tool-activity-exit")).toBeNull();
    }
    act(() => vi.advanceTimersByTime(60000));
    expect(screen.getByText("Build complete")).toBeTruthy();
    expect(view.container.querySelector(".tool-activity-enter, .tool-activity-exit")).toBeNull();
  });

  it("keeps two rows, animates only a new invocation and restores both without replay", () => {
    const props = { now: 4000, onExpand: vi.fn() };
    const first = {
      ...activity,
      status: "done" as const,
      output: "Build complete",
      startedAt: 0,
      endedAt: 2000,
    };
    const next = { ...activity, id: "next", detail: "npm test", previous: first, startedAt: 3000 };
    const view = render(<ToolActivityPreview {...props} activity={first} />);
    const firstRow = screen.getByText("Build complete").parentElement;
    view.rerender(<ToolActivityPreview {...props} activity={next} />);
    expect(screen.getByText("Build complete").parentElement).toBe(firstRow);
    expect(screen.getByText("2s")).toBeTruthy();
    expect(screen.getByText("1s")).toBeTruthy();
    const incoming = view.container.querySelector(".tool-activity-enter");
    expect(incoming?.textContent).toContain("npm test");
    const update = { ...next, output: "Tests passed" };
    view.rerender(<ToolActivityPreview {...props} activity={update} />);
    expect(screen.getByText("Tests passed").parentElement).toBe(incoming);
    const third = {
      ...activity,
      id: "third",
      detail: "ls",
      previous: update,
      additionalRunning: 1,
    };
    view.rerender(<ToolActivityPreview {...props} activity={third} />);
    expect(screen.queryByText("Build complete")).toBeNull();
    expect(screen.getByText("Tests passed").parentElement).toBe(incoming);
    expect(screen.queryByText("+1")).toBeNull();
    expect(view.container.querySelector(".tool-activity-enter")?.textContent).toContain("ls");
    view.unmount();
    const restored = render(<ToolActivityPreview {...props} activity={third} />);
    expect(screen.getAllByRole("status")).toHaveLength(2);
    expect(restored.container.querySelector(".tool-activity-enter")).toBeNull();
  });
});
