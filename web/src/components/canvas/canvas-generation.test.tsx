import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { fireEvent, render, screen } from "@testing-library/react";
import { describe, expect, it, vi } from "vitest";
import { api } from "@/lib/api";
import { emptyCanvas } from "@/lib/canvas";
import type { CanvasGeneration as Generation } from "@/lib/canvas-creative";
import { SessionStreamContext } from "@/lib/session-stream-context";
import { SessionStreams } from "@/lib/session-streams";
import { CanvasGeneration } from "./canvas-generation";

vi.mock("@/lib/api", () => ({
  api: { listCanvas: vi.fn() },
  errorMessage: (error: Error) => error.message,
}));
vi.mock("./canvas-versions", () => ({ CanvasVersionReview: () => null }));
const node: Generation = {
  id: "first",
  kind: "generation",
  modality: "text",
  prompt: "Keep this direction",
  x: 0,
  y: 0,
  width: 280,
  height: 220,
  versions: [{ id: "old", text: "Retained result", prompt: "Original", created_at: 1 }],
  active_version: "old",
};

async function setup(agent = "/root/first") {
  vi.mocked(api.listCanvas).mockResolvedValue({
    workflow_api: true,
    role: "owner",
    nodes: [
      { id: "board", updated_at: 1, revision: "r", meta: { ...emptyCanvas(), items: [node] } },
    ],
  });
  const streams = new SessionStreams(vi.fn());
  const stream = streams.get("session");
  await stream.canvas.load();
  const runner = stream.canvasWorkflow;
  const progress = {
    ...runner.getSnapshot(),
    running: true,
    current: "first",
    active: ["first", "second"],
    total: 2,
    steps: [
      { node_id: "first", agent_id: agent, status: "running" },
      { node_id: "second", agent_id: "/root/second", status: "running" },
    ],
  };
  const snapshot = vi.spyOn(runner, "getSnapshot").mockReturnValue(progress);
  const cancel = vi.spyOn(runner, "cancel").mockResolvedValue();
  const client = new QueryClient();
  const tree = () => (
    <QueryClientProvider client={client}>
      <SessionStreamContext value={streams}>
        <CanvasGeneration store={stream.canvas} node={node} selected onReference={vi.fn()} />
      </SessionStreamContext>
    </QueryClientProvider>
  );
  return { ...render(tree()), tree, snapshot, progress, cancel, stream };
}

describe("generation branch controls", () => {
  it("stops only the named child and shows a stopped branch with its retained result", async () => {
    const view = await setup();
    fireEvent.click(screen.getByRole("button", { name: "Stop this branch" }));
    expect(view.cancel).toHaveBeenCalledWith("first");
    view.snapshot.mockReturnValue({
      ...view.progress,
      current: "second",
      active: ["second"],
      steps: [
        {
          node_id: "first",
          agent_id: "/root/first",
          status: "cancelled",
          error: "This branch was stopped.",
        },
        view.progress.steps[1],
      ],
    });
    view.rerender(view.tree());
    expect(screen.getByText("Branch stopped")).toBeTruthy();
    expect(screen.getByText("Retained result")).toBeTruthy();
    expect(screen.queryByRole("button", { name: "Stop this branch" })).toBeNull();
    fireEvent.click(screen.getByRole("button", { name: "Expand generation controls" }));
    expect(screen.getByRole("textbox", { name: "Generation node prompt" })).toHaveProperty(
      "disabled",
      false,
    );
    expect(screen.getByRole("button", { name: "Generate text" })).toHaveProperty("disabled", true);
    view.stream.destroy();
  });
  it("labels legacy root-owned stop as affecting the entire workflow", async () => {
    const view = await setup("/root");
    expect(screen.queryByRole("button", { name: "Stop this branch" })).toBeNull();
    fireEvent.click(screen.getByRole("button", { name: "Stop entire workflow" }));
    expect(view.cancel).toHaveBeenCalledWith(undefined);
    view.stream.destroy();
  });
});
