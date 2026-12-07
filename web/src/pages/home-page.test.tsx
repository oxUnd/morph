import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { createMemoryHistory, createRouter, RouterProvider } from "@tanstack/react-router";
import { render, screen, within } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { afterEach, beforeEach, expect, it, vi } from "vitest";
import { api } from "@/lib/api";
import { clearAuth, setAuth } from "@/lib/auth";
import { router } from "@/router";

beforeEach(() => {
  clearAuth();
  window.localStorage.setItem("morph_theme", "light");
  vi.spyOn(api, "health").mockResolvedValue({ status: "ok", setup_required: false, ts: 0 });
  vi.stubGlobal(
    "ResizeObserver",
    class {
      observe() {}
      disconnect() {}
    },
  );
});

afterEach(() => vi.unstubAllGlobals());

function mount(path = "/") {
  const client = new QueryClient({ defaultOptions: { queries: { retry: false, gcTime: 0 } } });
  const testRouter = createRouter({
    routeTree: router.routeTree,
    history: createMemoryHistory({ initialEntries: [path] }),
  });
  render(
    <QueryClientProvider client={client}>
      <RouterProvider router={testRouter} />
    </QueryClientProvider>,
  );
  return testRouter;
}

it.each(["Sign in", "Open workspace"])(
  "opens the existing sign-in flow from %s",
  async (action) => {
    const testRouter = mount();
    const user = userEvent.setup();
    await screen.findByRole("heading", { name: "An agent for your everyday work." });
    expect(screen.queryByLabelText("Password")).toBeNull();
    await user.click(screen.getByRole("link", { name: action }));
    await screen.findByLabelText("Username");
    expect(testRouter.state.location.pathname).toBe("/signin");
    expect(screen.getByLabelText("Password").getAttribute("autocomplete")).toBe("current-password");
  },
);

it("preserves the sign-in gate and destination for protected conversation links", async () => {
  const testRouter = mount("/sessions/protected-conversation");
  await screen.findByLabelText("Username");
  expect(screen.queryByRole("heading", { name: "An agent for your everyday work." })).toBeNull();
  expect(testRouter.state.location.pathname).toBe("/sessions/protected-conversation");
});

it("returns signed-in users from the sign-in entry to their workspace", async () => {
  vi.spyOn(api, "me").mockResolvedValue({ user_id: "tester", username: "tester", role: "user" });
  vi.spyOn(api, "listSessions").mockResolvedValue({
    items: [],
    limit: 50,
    offset: 0,
    has_more: false,
  });
  setAuth("fixture-token", "tester");
  const testRouter = mount("/signin");
  await screen.findByRole("heading", { name: "Your agent workspace is ready" });
  expect(testRouter.state.location.pathname).toBe("/");
});

it.each(["/signin", "/sessions/protected-conversation"])(
  "returns signed-out visitors to the homepage through the Morph mark from %s",
  async (path) => {
    const testRouter = mount(path);
    const user = userEvent.setup();
    await screen.findByLabelText("Username");
    await user.click(screen.getByRole("link", { name: "Morph home" }));
    await screen.findByRole("heading", { name: "An agent for your everyday work." });
    expect(testRouter.state.location.pathname).toBe("/");
  },
);

it.each(["sidebar", "header"])(
  "returns signed-in visitors to the workspace homepage through the %s mark",
  async (entry) => {
    vi.spyOn(api, "me").mockResolvedValue({ user_id: "tester", username: "tester", role: "user" });
    vi.spyOn(api, "listSessions").mockResolvedValue({
      items: [
        {
          id: "recent",
          name: "recent",
          title: "Existing conversation",
          model: "fixture",
          created_at: 1,
          updated_at: 2,
        },
      ],
      limit: 50,
      offset: 0,
      has_more: false,
    });
    vi.spyOn(api, "listMessages").mockResolvedValue({ items: [], limit: 50, has_more: false });
    vi.spyOn(globalThis, "fetch").mockRejectedValue(new Error("No live stream in this fixture"));
    setAuth("fixture-token", "tester");
    const testRouter = mount("/sessions/recent");
    const user = userEvent.setup();
    await screen.findByRole("heading", { name: "Existing conversation" });
    if (entry === "sidebar")
      await user.click(screen.getByRole("button", { name: "Open navigation" }));
    const container =
      entry === "sidebar"
        ? screen.getByRole("complementary")
        : screen
            .getAllByRole("banner")
            .find((header) => within(header).queryByRole("link", { name: "Workspace home" }));
    if (!container) throw new Error("Workspace brand navigation is missing");
    await user.click(within(container).getByRole("link", { name: "Workspace home" }));
    await screen.findByRole("heading", { name: "Your agent workspace is ready" });
    expect(testRouter.state.location.pathname).toBe("/workspace");
    expect(screen.queryByRole("heading", { name: "Existing conversation" })).toBeNull();
    expect(screen.queryByRole("button", { name: "Close navigation" })).toBeNull();
  },
);
