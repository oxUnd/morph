import { describe, expect, it } from "vitest";
import { currentToolActivity } from "./tool-activity";
import { type ToolItem, toolRows } from "./tool-presentation";

function event(id: string, time: number, fields: Partial<ToolItem> = {}): ToolItem {
  return {
    kind: "tool",
    phase: "call",
    id,
    turnId: "turn",
    toolCallId: "command",
    tool: "exec",
    args: { command: "npm run build", private_parameter: "private-request" },
    status: "running",
    startedAt: time,
    endedAt: time,
    ...fields,
  };
}

describe("collapsed tool activity", () => {
  it.each(["done", "error", "stopped"] as const)(
    "retains the terminal %s state even if late stream output arrives",
    (status) => {
      const result = event("result", 2, { phase: "result", status, result: "Result detail" });
      const late = event("late", 3, { phase: "stream", stream: "Late output" });
      expect(currentToolActivity(toolRows([event("request", 1), result, late]))).toMatchObject({
        status,
        output: "Result detail",
      });
    },
  );

  it("shows the concrete operation without exposing the raw request", () => {
    const activity = currentToolActivity(toolRows([event("request", 1)]));
    expect(activity).toMatchObject({ name: "Run command", detail: "npm run build", output: "" });
    expect(JSON.stringify(activity)).not.toContain("private-request");
    expect(
      currentToolActivity(
        toolRows([event("unknown", 2, { tool: "custom", args: '{"token":"private-request"}' })]),
      ),
    ).toMatchObject({ name: "custom", detail: "", output: "" });
  });

  it("stays on the newest invocation while older calls stream or finish", () => {
    const first = event("first", 1);
    const second = event("second", 2, {
      toolCallId: "search",
      tool: "deepseek_web",
      args: { action: "search", query: "2026 colors" },
    });
    const output = event("output", 3, { phase: "stream", stream: "Compiling files\n" });
    expect(currentToolActivity(toolRows([first, second]))).toMatchObject({
      detail: "2026 colors",
      additionalRunning: 1,
    });
    expect(currentToolActivity(toolRows([first, second, output]))).toMatchObject({
      detail: "2026 colors",
      output: "",
      additionalRunning: 1,
    });
    const completed = event("complete", 4, {
      phase: "result",
      status: "done",
      result: { stdout: "Build complete" },
    });
    const late = event("late", 5, { phase: "stream", stream: "late output" });
    expect(currentToolActivity(toolRows([first, second, output, completed, late]))).toMatchObject({
      detail: "2026 colors",
      additionalRunning: 0,
    });
    const searchResult = {
      ...second,
      id: "search-result",
      phase: "result" as const,
      status: "done" as const,
      result: "Search complete",
    };
    expect(currentToolActivity(toolRows([first, second, searchResult, output]))).toMatchObject({
      detail: "2026 colors",
      output: "Search complete",
      previous: { name: "Run command", output: "Compiling files", status: "running" },
      additionalRunning: 1,
    });
  });

  it("uses the last two invocations even when previous results arrive late or plans intervene", () => {
    const first = event("a", 0);
    const second = event("b", 1000, { toolCallId: "b" });
    const third = event("c", 2000, { toolCallId: "c" });
    const done = event("done", 4000, {
      toolCallId: "b",
      phase: "result",
      status: "error",
      result: "Build failed",
    });
    const plan = event("plan", 5000, { toolCallId: "p", tool: "plan" });
    const activity = currentToolActivity(toolRows([first, second, third, done, plan]));
    expect(activity).toMatchObject({
      startedAt: 2000,
      status: "running",
      additionalRunning: 1,
      previous: { startedAt: 1000, endedAt: 4000, status: "error", output: "Build failed" },
    });
    expect(activity?.previous?.id).not.toBe(activity?.id);
  });

  it("keeps the latest finished result between calls and excludes plan state tools", () => {
    const result = event("complete", 4, {
      phase: "result",
      status: "done",
      result: { data: { stdout: "Build complete" } },
    });
    const plan = event("plan", 6, { tool: "plan", toolCallId: "plan" });
    const update = event("update", 7, { tool: "update_plan", toolCallId: "update" });
    expect(
      currentToolActivity(toolRows([event("request", 1), result, plan, update])),
    ).toMatchObject({ output: "Build complete", additionalRunning: 0 });
    expect(currentToolActivity(toolRows([plan, update]))).toBeUndefined();
  });

  it("updates the real output line without changing the call identity", () => {
    const request = event("request", 1);
    const first = event("stream", 2, { phase: "stream", stream: "Old line\n\u001b[32mBuilding" });
    const partial = currentToolActivity(toolRows([request, first]));
    expect(partial?.output).toBe("Building");
    const longer = currentToolActivity(
      toolRows([request, { ...first, stream: `${first.stream} 50%\u001b[0m\n\n` }]),
    );
    expect(longer?.output).toBe("Building 50%");
    expect(longer?.id).toBe(partial?.id);
    const next = currentToolActivity(
      toolRows([request, { ...first, stream: "Old line\nBuilding 50%\rBuilding 75%\n" }]),
    );
    expect(next?.output).toBe("Building 75%");
    expect(next?.id).toBe(partial?.id);
  });

  it.each([
    [{ stdout: "First\nLatest\n" }, "Latest"],
    [{ data: { output: '{"content":[{"type":"text","text":"Fetched page"}]}' } }, "Fetched page"],
    [
      {
        content: [
          { type: "image", data: "private-image" },
          { type: "text", text: "Search result" },
        ],
      },
      "Search result",
    ],
    [{ stdout: "123" }, "123"],
    [{ private_field: "private-result" }, ""],
  ])("extracts readable results without showing an opaque result object", (result, output) => {
    expect(
      currentToolActivity(
        toolRows([event("result", 2, { phase: "result", status: "done", result })]),
      )?.output,
    ).toBe(output);
  });

  it("uses the complete returned agent ID and never guesses it from a task name", () => {
    const request = event("spawn", 1, { tool: "spawn_agent", args: { task_name: "short-name" } });
    expect(currentToolActivity(toolRows([request]))?.detail).toBe("");
    const result = {
      ...request,
      id: "spawned",
      phase: "result" as const,
      status: "done" as const,
      result: { data: { agent_id: "/root/research/complete-canonical-agent-id" } },
    };
    expect(currentToolActivity(toolRows([request, result]))?.detail).toBe(
      "/root/research/complete-canonical-agent-id",
    );
  });
});
