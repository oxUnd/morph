import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import {
  createBrowserHistory,
  createMemoryHistory,
  createRouter,
  Outlet,
  RouterProvider,
} from "@tanstack/react-router";
import { act, fireEvent, render, screen, waitFor, within } from "@testing-library/react";
import type { ReactNode } from "react";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { api } from "@/lib/api";
import { SessionStreamContext } from "@/lib/session-stream-context";
import { SessionStreams } from "@/lib/session-streams";
import { router } from "@/router";
import type { SessionAgent } from "@/types/agents";

vi.mock("@/components/auth/auth-gate", () => ({
  AuthGate: ({ children }: { children: ReactNode }) => children,
}));
vi.mock("@/components/layout/app-shell", () => ({ AppShell: () => <Outlet /> }));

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

async function fixture(history = createMemoryHistory({ initialEntries: ["/sessions/session"] })) {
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
  const testRouter = createRouter({
    routeTree: router.routeTree,
    history,
    scrollRestoration: true,
  });
  const view = render(
    <QueryClientProvider client={client}>
      <SessionStreamContext value={registry}>
        <RouterProvider router={testRouter} />
      </SessionStreamContext>
    </QueryClientProvider>,
  );
  await screen.findByRole("textbox", { hidden: true });
  return {
    ...view,
    parent,
    history,
    router: testRouter,
    dispose: () => {
      view.unmount();
      history.destroy();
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
    vi.stubGlobal("scrollTo", vi.fn());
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
    vi.spyOn(api, "listSessions").mockResolvedValue({
      items: [
        {
          id: "session",
          name: "session",
          title: "Parent conversation",
          model: "fixture",
          created_at: 1,
          updated_at: 2,
        },
      ],
      limit: 50,
      offset: 0,
      has_more: false,
    });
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
    const view = await fixture();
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
    await screen.findByRole("textbox");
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

  it("pushes child views into browser history and restores them with Back and Forward", async () => {
    window.history.replaceState(null, "", "/sessions/session");
    const initialLength = window.history.length;
    const view = await fixture(createBrowserHistory());
    const input = screen.getByRole("textbox");
    fireEvent.click(screen.getByRole("button", { name: "View session agents" }));
    fireEvent.click(await screen.findByRole("button", { name: "Open agent /root/reader" }));
    const reader = await screen.findByRole("region", { name: "Agent feed /root/reader" });
    expect(new URLSearchParams(window.location.search).get("agent")).toBe("/root/reader");
    expect(window.history.length).toBe(initialLength + 1);

    fireEvent.click(within(reader).getByRole("button", { name: "View session agents" }));
    fireEvent.click(await screen.findByRole("button", { name: "Open agent /root/reader" }));
    await waitFor(() =>
      expect(screen.queryByRole("complementary", { name: "Session agents" })).toBeNull(),
    );
    expect(window.history.length).toBe(initialLength + 1);

    fireEvent.click(within(reader).getByRole("button", { name: "View session agents" }));
    fireEvent.click(await screen.findByRole("button", { name: "Open agent /root/reviewer" }));
    await screen.findByRole("region", { name: "Agent feed /root/reviewer" });
    expect(new URLSearchParams(window.location.search).get("agent")).toBe("/root/reviewer");
    expect(window.history.length).toBe(initialLength + 2);

    act(() => window.history.back());
    expect(await screen.findByRole("region", { name: "Agent feed /root/reader" })).toBe(reader);
    act(() => window.history.back());
    expect(await screen.findByRole("textbox")).toBe(input);
    expect((input as HTMLTextAreaElement).value).toBe("Keep my draft");
    expect(window.location.search).toBe("");

    act(() => window.history.forward());
    expect(await screen.findByRole("region", { name: "Agent feed /root/reader" })).toBe(reader);
    act(() => window.history.forward());
    await screen.findByRole("region", { name: "Agent feed /root/reviewer" });
    view.dispose();
    const restored = await fixture(createBrowserHistory());
    const reviewer = await screen.findByRole("region", { name: "Agent feed /root/reviewer" });
    fireEvent.click(within(reviewer).getByRole("button", { name: "Back to main conversation" }));
    await screen.findByRole("textbox");
    expect(window.location.search).toBe("");
    expect(window.history.length).toBe(initialLength + 2);
    act(() => window.history.forward());
    await screen.findByRole("region", { name: "Agent feed /root/reader" });
    restored.dispose();
    window.history.replaceState(null, "", "/");
  });

  it("returns to the existing main entry on repeated child visits without accumulating history", async () => {
    const view = await fixture(
      createMemoryHistory({ initialEntries: ["/workspace", "/sessions/session"] }),
    );
    const input = screen.getByRole("textbox");
    for (const id of ["/root/reader", "/root/reviewer", "/root/reader", "/root/reviewer"]) {
      fireEvent.click(screen.getByRole("button", { name: "View session agents" }));
      fireEvent.click(await screen.findByRole("button", { name: `Open agent ${id}` }));
      const child = await screen.findByRole("region", { name: `Agent feed ${id}` });
      fireEvent.click(within(child).getByRole("button", { name: "Back to main conversation" }));
      expect(await screen.findByRole("textbox")).toBe(input);
      expect(view.history.location.href).toBe("/sessions/session");
      expect(view.history.length).toBe(3);
    }
    act(() => view.history.back());
    await waitFor(() => expect(view.router.state.location.pathname).toBe("/workspace"));
    view.dispose();
  });

  it.each([false, true])(
    "replaces a direct child URL when no main entry was recorded (previous page: %s)",
    async (hasPrevious) => {
      const path = `/sessions/session?agent=${encodeURIComponent("/root/reader")}`;
      const entries = hasPrevious ? ["/workspace", path] : [path];
      const initialLength = entries.length;
      const view = await fixture(createMemoryHistory({ initialEntries: entries }));
      const child = await screen.findByRole("region", { name: "Agent feed /root/reader" });
      fireEvent.click(within(child).getByRole("button", { name: "Back to main conversation" }));
      await screen.findByRole("textbox");
      expect(view.history.location.href).toBe("/sessions/session");
      expect(view.history.length).toBe(initialLength);
      if (hasPrevious) {
        act(() => view.history.back());
        await waitFor(() => expect(view.router.state.location.pathname).toBe("/workspace"));
      }
      view.dispose();
    },
  );

  it("restores a nested child from its URL after remounting without adding history entries", async () => {
    const id = "/root/reader/reviewer";
    vi.mocked(api.listAgents).mockResolvedValue({ agents: [{ ...agents[1], agent_id: id }] });
    const path = `/sessions/session?agent=${encodeURIComponent(id)}`;
    for (let mount = 0; mount < 2; mount++) {
      const view = await fixture(createMemoryHistory({ initialEntries: [path] }));
      const child = await screen.findByRole("region", { name: `Agent feed ${id}` });
      await within(child).findByText(`Result for ${id}`);
      expect(view.router.state.location.search).toEqual({ agent: id });
      expect(view.history.length).toBe(1);
      view.dispose();
    }
  });

  it("shows empty/error roster states and retries without invoking an agent", async () => {
    const list = vi.mocked(api.listAgents).mockRejectedValue(new Error("Offline"));
    const view = await fixture();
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
    const view = await fixture();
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
