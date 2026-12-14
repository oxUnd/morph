import { act, fireEvent, render, screen, within } from "@testing-library/react";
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
  const agentId = "/root/research_team/workspace_review/demo_scout";
  it.each([
    { agent_id: agentId },
    JSON.stringify({ agent_id: agentId }),
    { ok: true, data: { agent_id: agentId } },
    { ok: true, data: { text: JSON.stringify({ agent_id: agentId }) } },
  ])("shows the full returned agent identity rather than the requested task name", (payload) => {
    render(
      <ToolCallCard
        run={run(
          {
            ...request,
            tool: "spawn_agent",
            args: { task_name: "demo_scout", message: "Private task instructions" },
          },
          { ...result, tool: "spawn_agent", result: payload },
        )}
        onInspect={vi.fn()}
      />,
    );
    const button = screen.getByRole("button", { name: `Start agent Done: ${agentId}` });
    expect(within(button).getByText(agentId).textContent).toBe(agentId);
    expect(within(button).queryByText("demo_scout", { exact: true })).toBeNull();
    expect(screen.queryByText("Private task instructions")).toBeNull();
  });

  it("does not fabricate a canonical agent identity before one is returned", () => {
    const pending = { ...request, tool: "spawn_agent", args: { task_name: "demo_scout" } };
    const view = render(<ToolCallCard run={run(pending)} onInspect={vi.fn()} />);
    expect(screen.getByRole("button", { name: "Start agent Requested" }).textContent).not.toContain(
      "demo_scout",
    );
    view.rerender(
      <ToolCallCard
        run={run(pending, { ...result, tool: "spawn_agent", result: "Started" })}
        onInspect={vi.fn()}
      />,
    );
    expect(screen.getByRole("button", { name: "Start agent Done" }).textContent).not.toContain(
      "demo_scout",
    );
  });
  it("uses a readable name while retaining the technical identifier for inspection", () => {
    render(<ToolCallCard run={run(request)} onInspect={vi.fn()} />);
    const button = screen.getByRole("button", { name: /Run command Requested/ });
    expect(button.textContent).toContain("Run command");
    expect(button.title).toBe("exec");
    expect(button.closest("[data-tool-call-id]")?.getAttribute("data-tool-call-id")).toBe("call");
  });
  it("keeps the original call parameters on the small hover icon through completion", () => {
    const inspect = vi.fn();
    const args = { command: "work", options: { path: "file.txt", count: 2 } };
    const call = { ...request, args };
    const view = render(<ToolCallCard run={run(call)} onInspect={inspect} />);
    const icon = screen.getByRole("button", { name: "Tool call parameters" });
    expect(screen.queryByText(/"options"/)).toBeNull();
    fireEvent.pointerEnter(icon, { pointerType: "mouse" });
    const panel = screen.getByRole("dialog", { name: "exec parameters" });
    expect(panel.querySelector("pre")?.textContent).toBe(JSON.stringify(args, null, 2));
    fireEvent.pointerLeave(icon);
    fireEvent.pointerEnter(panel);
    view.rerender(<ToolCallCard run={run(call, stream, result)} onInspect={inspect} />);
    expect(screen.getByRole("dialog")).toBe(panel);
    expect(panel.textContent).toContain('"path": "file.txt"');
    expect(inspect).not.toHaveBeenCalled();
    expect(
      screen.getByRole("button", { name: /Run command Done/ }).getAttribute("aria-expanded"),
    ).toBe("false");
  });
  it("preserves nested JSON indentation and exact text for long paths", () => {
    const path = `/output/${"a".repeat(180)}.mp4`;
    const args = { reference_videos: [path], prompt: "A long prompt ".repeat(25) };
    render(<ToolCallCard run={run({ ...request, args })} onInspect={vi.fn()} />);
    fireEvent.click(screen.getByRole("button", { name: "Tool call parameters" }));
    const pre = screen.getByRole("dialog").querySelector("pre");
    expect(pre?.textContent).toBe(JSON.stringify(args, null, 2));
    const lines = pre?.querySelectorAll("span");
    expect(lines?.[2]?.textContent).toBe(`    "${path}"`);
    expect(lines?.[2]?.style.paddingInlineStart).toContain("4ch");
    expect(lines?.[2]?.style.textIndent).toContain("4ch");
    expect(lines?.[4]?.style.paddingInlineStart).toContain("2ch");
  });
  it("keeps long parameters open while dragging outside the scroll area", () => {
    const command = "work\n".repeat(300);
    render(<ToolCallCard run={run({ ...request, args: { command } })} onInspect={vi.fn()} />);
    const icon = screen.getByRole("button", { name: "Tool call parameters" });
    fireEvent.pointerEnter(icon);
    const panel = screen.getByRole("dialog");
    const pre = panel.querySelector("pre");
    if (!pre) throw new Error("Missing parameter scroll area");
    expect(pre.className).toContain("overflow-y-auto");
    expect(pre.textContent).toBe(JSON.stringify({ command }, null, 2));
    vi.useFakeTimers();
    try {
      fireEvent.pointerLeave(icon);
      fireEvent.pointerEnter(panel);
      act(() => vi.advanceTimersByTime(500));
      expect(screen.getByRole("dialog")).toBe(panel);
      fireEvent.pointerDown(pre);
      fireEvent.pointerLeave(panel);
      act(() => vi.advanceTimersByTime(500));
      expect(screen.getByRole("dialog")).toBe(panel);
      fireEvent.click(screen.getByRole("button", { name: "Close parameters" }));
      expect(screen.queryByRole("dialog")).toBeNull();
    } finally {
      vi.useRealTimers();
    }
  });
  it("closes an unpinned preview after leaving both surfaces", () => {
    render(<ToolCallCard run={run(request)} onInspect={vi.fn()} />);
    const icon = screen.getByRole("button", { name: "Tool call parameters" });
    fireEvent.pointerEnter(icon);
    vi.useFakeTimers();
    try {
      fireEvent.pointerLeave(icon);
      expect(screen.getByRole("dialog")).toBeTruthy();
      act(() => vi.advanceTimersByTime(500));
      expect(screen.queryByRole("dialog")).toBeNull();
    } finally {
      vi.useRealTimers();
    }
  });
  it("distinguishes empty parameters from a missing request", () => {
    const view = render(<ToolCallCard run={run({ ...request, args: {} })} onInspect={vi.fn()} />);
    fireEvent.click(screen.getByRole("button", { name: "Tool call parameters" }));
    expect(screen.getByText("{}")).toBeTruthy();
    view.rerender(<ToolCallCard run={run(result)} onInspect={vi.fn()} />);
    expect(screen.getByText("Parameters unavailable.")).toBeTruthy();
  });
  it("keeps the same trigger and manually opened contents throughout the lifecycle", () => {
    const inspect = vi.fn();
    const view = render(<ToolCallCard run={run(request)} onInspect={inspect} />);
    const trigger = screen.getByRole("button", { name: /Run command Requested/ });
    fireEvent.click(trigger);
    expect(screen.getByText("Waiting for tool output…")).toBeTruthy();
    expect(screen.queryByText("Request")).toBeNull();
    expect(screen.queryByText(/"command"/)).toBeNull();
    view.rerender(<ToolCallCard run={run(request, stream)} onInspect={inspect} />);
    expect(screen.getByRole("button", { name: /Run command Running/ })).toBe(trigger);
    expect(screen.getByText("First output")).toBeTruthy();
    view.rerender(<ToolCallCard run={run(request, stream, result)} onInspect={inspect} />);
    expect(screen.getByRole("button", { name: /Run command Done/ })).toBe(trigger);
    expect(trigger.querySelector(".lucide-terminal")).not.toBeNull();
    expect(trigger.querySelector(".lucide-check")).toBeNull();
    expect(trigger.getAttribute("aria-expanded")).toBe("true");
    expect(screen.getByText("First output")).toBeTruthy();
    expect(screen.getByText("Final output")).toBeTruthy();
    expect(screen.queryByText("Full result")).toBeNull();
    expect(inspect).toHaveBeenCalledOnce();
  });

  it("keeps uninspected output collapsed during progress and completion", () => {
    const view = render(<ToolCallCard run={run(request, stream)} onInspect={vi.fn()} />);
    expect(
      screen.getByRole("button", { name: /Run command Running/ }).getAttribute("aria-expanded"),
    ).toBe("false");
    view.rerender(<ToolCallCard run={run(request, stream, result)} onInspect={vi.fn()} />);
    expect(
      screen.getByRole("button", { name: /Run command Done/ }).getAttribute("aria-expanded"),
    ).toBe("false");
  });

  it("retains a manual collapse when subsequent progress and a failure arrive", () => {
    const view = render(<ToolCallCard run={run(request, stream)} onInspect={vi.fn()} />);
    fireEvent.click(screen.getByRole("button", { name: /Run command Running/ }));
    fireEvent.click(screen.getByRole("button", { name: /Run command Running/ }));
    view.rerender(
      <ToolCallCard
        run={run(request, stream, { ...result, status: "error" })}
        onInspect={vi.fn()}
      />,
    );
    expect(
      screen.getByRole("button", { name: /Run command Failed/ }).getAttribute("aria-expanded"),
    ).toBe("false");
    expect(
      screen
        .getByRole("button", { name: /Run command Failed/ })
        .querySelector(".lucide-triangle-alert"),
    ).not.toBeNull();
  });

  it("joins progress chunks once and gives the terminal result precedence over late progress", () => {
    render(
      <ToolCallCard
        run={run(request, stream, result, { ...stream, id: "late", stream: "Second output" })}
        onInspect={vi.fn()}
      />,
    );
    fireEvent.click(screen.getByRole("button", { name: /Run command Done/ }));
    expect(screen.getByText(/Second output/).textContent).toBe("First output\nSecond output");
    expect(screen.getAllByText(/Second output/)).toHaveLength(1);
    expect(screen.getByText("Final output")).toBeTruthy();
  });

  it("keeps failures collapsed and shows their structured result on demand without request details", () => {
    render(
      <ToolCallCard
        run={run({ ...result, status: "error", result: { ok: false, files: ["log.txt"] } })}
        onInspect={vi.fn()}
      />,
    );
    const card = screen
      .getByRole("button", { name: /Run command Failed/ })
      .closest("[data-tool-call-id]") as HTMLElement;
    expect(within(card).queryByRole("region", { name: "Result" })).toBeNull();
    fireEvent.click(within(card).getByRole("button", { name: /Run command Failed/ }));
    expect(within(card).queryByRole("region", { name: "Request" })).toBeNull();
    expect(within(card).getAllByText(/log.txt/)[0]?.textContent).toContain('"files"');
    expect(within(card).queryByText("Full result")).toBeNull();
  });

  it("shows stopped invocations without presenting a fabricated result", () => {
    render(<ToolCallCard run={run({ ...request, status: "stopped" })} onInspect={vi.fn()} />);
    fireEvent.click(screen.getByRole("button", { name: /Run command Stopped/ }));
    expect(screen.getByText("Tool stopped before a result was received.")).toBeTruthy();
    expect(screen.queryByRole("region", { name: "Result" })).toBeNull();
  });
});
