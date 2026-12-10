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
    render(<ToolActivityPreview activity={{ ...activity, status }} onExpand={vi.fn()} />);
    expect(screen.getByRole("status").textContent).toBe(label);
    expect(screen.getByText("Run command")).toBeTruthy();
  });

  it("keeps one tool block still while output, new lines and its result update in place", () => {
    vi.useFakeTimers();
    const props = { onExpand: vi.fn() };
    const view = render(<ToolActivityPreview {...props} activity={activity} />);
    const block = screen.getByText(activity.detail).parentElement?.parentElement;
    for (const output of ["Compiling", "Compiling 50%", "Running tests", "Build complete"]) {
      view.rerender(<ToolActivityPreview {...props} activity={{ ...activity, output }} />);
      expect(screen.getByText(output).parentElement).toBe(block);
      expect(view.container.querySelector(".tool-activity-enter, .tool-activity-exit")).toBeNull();
    }
    act(() => vi.advanceTimersByTime(60000));
    expect(screen.getByText("Build complete")).toBeTruthy();
    expect(view.container.querySelector(".tool-activity-enter, .tool-activity-exit")).toBeNull();
  });

  it("rolls the whole previous call out once only when a new call replaces it", () => {
    vi.useFakeTimers();
    const props = { onExpand: vi.fn() };
    const view = render(
      <ToolActivityPreview {...props} activity={{ ...activity, output: "Build complete" }} />,
    );
    const next = { ...activity, id: "next-call", detail: "npm run test" };
    view.rerender(<ToolActivityPreview {...props} activity={next} />);
    const exiting = view.container.querySelector(".tool-activity-exit");
    const entering = view.container.querySelector(".tool-activity-enter");
    expect(exiting?.getAttribute("aria-hidden")).toBe("true");
    expect(exiting?.textContent).toContain("Build complete");
    expect(entering?.textContent).toContain("npm run test");
    view.rerender(
      <ToolActivityPreview {...props} activity={{ ...next, output: "Tests passed" }} />,
    );
    expect(view.container.querySelector(".tool-activity-exit")).toBe(exiting);
    expect(view.container.querySelector(".tool-activity-enter")).toBe(entering);
    expect(entering?.textContent).toContain("Tests passed");
    act(() => vi.advanceTimersByTime(260));
    expect(view.container.querySelector(".tool-activity-exit, .tool-activity-enter")).toBeNull();
    act(() => vi.advanceTimersByTime(60000));
    expect(screen.getByText("Tests passed")).toBeTruthy();
    expect(view.container.querySelector(".tool-activity-exit, .tool-activity-enter")).toBeNull();
  });

  it("replaces interrupted transitions with the newest call and cleans up without animation events", () => {
    vi.useFakeTimers();
    const props = { onExpand: vi.fn() };
    const view = render(<ToolActivityPreview {...props} activity={activity} />);
    const second = { ...activity, id: "second", detail: "second command" };
    const third = { ...activity, id: "third", detail: "third command" };
    view.rerender(<ToolActivityPreview {...props} activity={second} />);
    view.rerender(<ToolActivityPreview {...props} activity={third} />);
    expect(screen.queryByText(activity.detail)).toBeNull();
    expect(view.container.querySelector(".tool-activity-exit")?.textContent).toContain(
      "second command",
    );
    expect(view.container.querySelector(".tool-activity-enter")?.textContent).toContain(
      "third command",
    );
    act(() => vi.advanceTimersByTime(260));
    expect(view.container.querySelector(".tool-activity-enter, .tool-activity-exit")).toBeNull();
    view.rerender(<ToolActivityPreview {...props} activity={{ ...third, id: "fourth" }} />);
    view.unmount();
    expect(vi.getTimerCount()).toBe(0);
  });
});
