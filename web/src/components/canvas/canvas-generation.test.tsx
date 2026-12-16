import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { fireEvent, render, screen } from "@testing-library/react";
import { useState } from "react";
import { describe, expect, it, vi } from "vitest";
import { api } from "@/lib/api";
import { emptyCanvas } from "@/lib/canvas";
import type { CanvasGeneration as Generation } from "@/lib/canvas-creative";
import type { CanvasStore } from "@/lib/canvas-store";
import { SessionStreamContext } from "@/lib/session-stream-context";
import { SessionStreams } from "@/lib/session-streams";
import { CanvasGeneration } from "./canvas-generation";
import { CanvasGenerationSheet } from "./canvas-generation-sheet";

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

function Card({ store, item }: { store: CanvasStore; item: Generation }) {
  const [id, change] = useState<string>();
  return (
    <>
      <CanvasGeneration store={store} node={item} editor={{ open: id === item.id, change }} />
      {id && (
        <CanvasGenerationSheet
          store={store}
          node={item}
          pane={{ width: 800, height: 600 }}
          view={{ x: 0, y: 0, zoom: 1 }}
          onReference={vi.fn()}
          onClose={() => change(undefined)}
        />
      )}
    </>
  );
}

async function setup(agent = "/root/first", item: Generation = node) {
  vi.mocked(api.listCanvas).mockResolvedValue({
    workflow_api: true,
    role: "owner",
    nodes: [
      { id: "board", updated_at: 1, revision: "r", meta: { ...emptyCanvas(), items: [item] } },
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
        <Card store={stream.canvas} item={item} />
      </SessionStreamContext>
    </QueryClientProvider>
  );
  return { ...render(tree()), tree, snapshot, progress, cancel, stream };
}

describe("generation branch controls", () => {
  it("keeps failure details out of the result, footer and floating controls", async () => {
    const view = await setup("/root", { ...node, status: "stale" });
    view.snapshot.mockReturnValue({
      ...view.progress,
      running: false,
      steps: [
        {
          node_id: "first",
          status: "failed",
          error_code: "output_timeout",
          error: "Raw diagnostic",
        },
      ],
    });
    view.rerender(view.tree());
    const toggle = screen.getByRole("button", { name: "Expand generation controls" });
    for (const expanded of [false, true]) {
      expect(toggle.getAttribute("aria-expanded")).toBe(String(expanded));
      expect(toggle.textContent).toBe("Version 1 of 1");
      expect(screen.getByText("Retained result")).toBeTruthy();
      expect(view.container.innerHTML).not.toMatch(
        /Raw diagnostic|verification timed out|Generation failed/i,
      );
      fireEvent.click(toggle);
    }
    view.stream.destroy();
  });
  it("keeps task activity and the retained result in one output viewport", async () => {
    const view = await setup("/root", { ...node, settings: { operation: "agent" } });
    expect(screen.getByRole("button", { name: "Mark current version final" })).toBeTruthy();
    fireEvent.click(screen.getByRole("button", { name: "Expand generation controls" }));
    const info = screen.getByRole("button", { name: "About agent tasks" });
    fireEvent.click(info);
    expect(screen.getByRole("dialog", { name: "About agent tasks" })).toBeTruthy();
    fireEvent.click(info);
    const instructions = screen.getByRole("textbox", { name: "Agent task instructions" });
    expect(instructions.closest("[data-generation-sheet]")).toBeTruthy();
    const body = screen.getByText("Retained result").closest("[data-canvas-control]");
    if (!body) throw new Error("Missing task card");
    expect(body.classList.contains("overflow-y-auto")).toBe(false);
    expect(body.contains(instructions)).toBe(false);
    for (const taskTurn of ["running-turn", undefined]) {
      view.snapshot.mockReturnValue({ ...view.progress, taskTurn, running: !!taskTurn });
      view.rerender(view.tree());
      const output = taskTurn
        ? screen.getByRole("region", { name: "Task activity" })
        : screen.getByText("Retained result");
      const viewport = output.closest(".overflow-auto");
      expect(viewport?.parentElement).toBe(body);
      expect(viewport?.contains(instructions)).toBe(false);
      expect(body.querySelectorAll(".overflow-auto, .overflow-y-auto")).toHaveLength(1);
    }
    view.stream.destroy();
  });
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
