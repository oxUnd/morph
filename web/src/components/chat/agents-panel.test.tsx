import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { act, fireEvent, render, screen, waitFor, within } from "@testing-library/react";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { api } from "@/lib/api";
import { SessionStreamContext } from "@/lib/session-stream-context";
import { SessionStreams } from "@/lib/session-streams";
import type { SessionAgent } from "@/types/agents";
import { ChatView } from "./chat-view";

const agents: SessionAgent[] = ["reader", "reviewer"].map((name) => ({
  agent_id: `/root/${name}`,
  name,
  description: `Assigned task for ${name}`,
  activity: "Finished",
  result: `${name} result`,
  status: "completed",
  started_at_ms: 1,
  ended_at_ms: 2,
  error_code: 0,
}));

function fixture() {
  const registry = new SessionStreams(vi.fn());
  const parent = registry.get("session");
  parent.setDraft("Keep my draft");
  parent.receive({ id: 1, event: "ready", data: "{}" });
  parent.receive({
    id: 2,
    event: "reasoning",
    data: JSON.stringify({ turn_id: "parent-turn", text: "Parent reasoning" }),
  });
  const client = new QueryClient({ defaultOptions: { queries: { retry: false, gcTime: 0 } } });
  const view = render(
    <QueryClientProvider client={client}>
      <SessionStreamContext value={registry}>
        <ChatView sessionId="session" title="Parent conversation" />
      </SessionStreamContext>
    </QueryClientProvider>,
  );
  return {
    ...view,
    parent,
    dispose: () => {
      view.unmount();
      registry.dispose();
      client.clear();
    },
  };
}

describe("Web agent navigation", () => {
  beforeEach(() => {
    vi.stubGlobal(
      "ResizeObserver",
      class {
        observe() {}
        disconnect() {}
      },
    );
    vi.stubGlobal("requestAnimationFrame", () => 1);
    vi.stubGlobal("cancelAnimationFrame", vi.fn());
    vi.stubGlobal(
      "fetch",
      vi.fn(
        (_url, init: RequestInit) =>
          new Promise((_resolve, reject) =>
            init.signal?.addEventListener("abort", () =>
              reject(new DOMException("Aborted", "AbortError")),
            ),
          ),
      ),
    );
    vi.spyOn(api, "listMessages").mockResolvedValue({ items: [], limit: 100, has_more: false });
    vi.spyOn(api, "listJobs").mockResolvedValue([]);
    vi.spyOn(api, "listAgents").mockResolvedValue({ agents });
    vi.spyOn(api, "agentEvents").mockImplementation(async (_session, id) => ({
      sequence: 6,
      events: [
        {
          name: "react.turn.begin",
          phase: "begin",
          data: { text: `Task for ${id}`, agent_id: id, agent_event_sequence: 1 },
        },
        {
          name: "react.reasoning.delta",
          data: { text: `Reasoning for ${id}`, agent_id: id, agent_event_sequence: 2 },
        },
        {
          name: "tool.call",
          data: {
            tool: "file_info",
            tool_call_id: "inspect",
            args: { path: "/workspace" },
            agent_id: id,
            agent_event_sequence: 3,
          },
        },
        {
          name: "tool.result",
          data: {
            tool: "file_info",
            tool_call_id: "inspect",
            result: { ok: true, data: { text: `Output for ${id}` } },
            agent_id: id,
            agent_event_sequence: 4,
          },
        },
        {
          name: "react.final",
          data: { text: `Result for ${id}`, agent_id: id, agent_event_sequence: 5 },
        },
        { name: "react.turn.end", phase: "end", data: { agent_id: id, agent_event_sequence: 6 } },
      ].map((event) => JSON.stringify({ ...event, turn_id: `${id}-turn` })),
    }));
  });
  afterEach(() => vi.unstubAllGlobals());

  it("opens independent reusable feeds while preserving the parent draft, details and reading position", async () => {
    const view = fixture();
    const input = screen.getByRole("textbox") as HTMLTextAreaElement;
    const parentReasoning = screen.getByRole("button", { name: /^Execution process:/ });
    fireEvent.click(parentReasoning);
    const viewport = parentReasoning.closest(".overflow-y-auto") as HTMLDivElement;
    Object.defineProperties(viewport, {
      scrollHeight: { configurable: true, value: 2000 },
      clientHeight: { configurable: true, value: 500 },
    });
    viewport.scrollTop = 123;
    fireEvent.scroll(viewport);
    fireEvent.click(screen.getByRole("button", { name: "View session agents" }));
    expect(document.activeElement).toBe(screen.getByRole("button", { name: "Close agents" }));
    const readerRow = await screen.findByRole("button", { name: "Open agent /root/reader" });
    const description = document.getElementById(readerRow.getAttribute("aria-describedby") || "");
    expect(description?.textContent).toContain("Completed");
    expect(description?.textContent).toContain("Assigned task for reader");
    fireEvent.click(readerRow);
    const child = await screen.findByRole("region", { name: "Agent feed /root/reader" });
    expect(document.activeElement).toBe(
      within(child).getByRole("button", { name: "Back to main conversation" }),
    );
    await within(child).findByText("Result for /root/reader");
    const childAgents = within(child).getByRole("button", { name: "View session agents" });
    fireEvent.click(childAgents);
    expect(document.activeElement).toBe(screen.getByRole("button", { name: "Close agents" }));
    fireEvent.click(screen.getByRole("button", { name: "Close agents" }));
    expect(document.activeElement).toBe(childAgents);
    expect(within(child).queryByText("Parent reasoning")).toBeNull();
    expect(within(child).queryByText("You")).toBeNull();
    expect(input.isConnected).toBe(true);
    expect(input.value).toBe("Keep my draft");
    fireEvent.click(within(child).getByRole("button", { name: /^Execution process:/ }));
    fireEvent.click(within(child).getByRole("button", { name: /Inspect file Done/ }));
    expect(within(child).getByText("Output for /root/reader")).toBeTruthy();
    act(() =>
      view.parent.receive({
        id: 3,
        event: "final",
        data: JSON.stringify({ turn_id: "parent-turn", text: "Parent background result" }),
      }),
    );
    expect(within(child).queryByText("Parent background result")).toBeNull();
    fireEvent.click(within(child).getByRole("button", { name: "Back to main conversation" }));
    expect(document.activeElement).toBe(
      screen.getByRole("button", { name: "View session agents" }),
    );
    expect(screen.getByRole("textbox")).toBe(input);
    expect(input.value).toBe("Keep my draft");
    expect(viewport.scrollTop).toBe(123);
    expect(parentReasoning.getAttribute("aria-expanded")).toBe("true");
    expect(screen.getByText("Parent background result")).toBeTruthy();
    fireEvent.click(screen.getByRole("button", { name: "View session agents" }));
    fireEvent.click(await screen.findByRole("button", { name: "Open agent /root/reviewer" }));
    const reviewer = await screen.findByRole("region", { name: "Agent feed /root/reviewer" });
    expect(document.activeElement).toBe(
      within(reviewer).getByRole("button", { name: "Back to main conversation" }),
    );
    await within(reviewer).findByText("Result for /root/reviewer");
    expect(within(reviewer).queryByText("Result for /root/reader")).toBeNull();
    expect(child.isConnected).toBe(true);
    view.dispose();
  });

  it("shows empty/error roster states and retries without invoking an agent", async () => {
    const list = vi.mocked(api.listAgents).mockRejectedValue(new Error("Offline"));
    const view = fixture();
    fireEvent.click(screen.getByRole("button", { name: "View session agents" }));
    await screen.findByText("Could not load agents: Offline");
    expect(screen.queryByText("0 running")).toBeNull();
    list.mockResolvedValue({ agents: [] });
    fireEvent.click(screen.getByRole("button", { name: "Refresh agents" }));
    await screen.findByText("No sub-agents in this conversation.");
    expect(screen.getByText("0 running")).toBeTruthy();
    list.mockResolvedValue({ agents: [{ ...agents[0], status: "running" }] });
    fireEvent.click(screen.getByRole("button", { name: "Refresh agents" }));
    await screen.findByText("1 running");
    list.mockRejectedValue(new Error("Offline"));
    fireEvent.click(screen.getByRole("button", { name: "Refresh agents" }));
    await screen.findByText("1 running · last known");
    expect(api.agentEvents).not.toHaveBeenCalled();
    fireEvent.click(screen.getByRole("button", { name: "Close agents" }));
    await waitFor(() =>
      expect(screen.queryByRole("complementary", { name: "Session agents" })).toBeNull(),
    );
    expect(document.activeElement).toBe(
      screen.getByRole("button", { name: "View session agents" }),
    );
    view.dispose();
  });

  it("keeps a child's completed plan in its own panel instead of its execution feed", async () => {
    vi.mocked(api.agentEvents).mockImplementation(async (_session, id) => ({
      sequence: 4,
      events: [
        {
          name: "react.turn.begin",
          phase: "begin",
          data: { text: "Assigned work", agent_event_sequence: 1 },
        },
        {
          name: "plan.updated",
          data: {
            agent_event_sequence: 2,
            kind: "plan_state",
            selected_plan_id: "child-plan",
            plans: [
              {
                id: "child-plan",
                name: "Child checklist",
                goal: "",
                steps: [{ id: 1, description: "Inspect child workspace", status: "completed" }],
              },
            ],
          },
        },
        { name: "react.final", data: { text: "Child work finished", agent_event_sequence: 3 } },
        { name: "react.turn.end", phase: "end", data: { agent_event_sequence: 4 } },
      ].map((event) =>
        JSON.stringify({ ...event, turn_id: `${id}-turn`, data: { ...event.data, agent_id: id } }),
      ),
    }));
    const view = fixture();
    fireEvent.click(screen.getByRole("button", { name: "View session agents" }));
    fireEvent.click(await screen.findByRole("button", { name: "Open agent /root/reader" }));
    const child = await screen.findByRole("region", { name: "Agent feed /root/reader" });
    const plan = await within(child).findByRole("complementary", { name: "Session plan" });
    const toggle = within(plan).getByRole("button", { name: "Plan: 1 of 1 tasks completed" });
    expect(plan.closest(".overflow-y-auto")).toBeNull();
    expect(toggle.getAttribute("aria-expanded")).toBe("true");
    expect(within(child).queryByRole("complementary", { name: "Completed plan" })).toBeNull();
    expect(within(child).queryByRole("button", { name: /^Execution process:/ })).toBeNull();
    expect(within(plan).getByText("Inspect child workspace")).toBeTruthy();
    expect(within(plan).getByRole("list", { name: "Plan tasks" })).toBeTruthy();
    fireEvent.click(toggle);
    expect(within(plan).queryByRole("list", { name: "Plan tasks" })).toBeNull();
    view.dispose();
  });
});
