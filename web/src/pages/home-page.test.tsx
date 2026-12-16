import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { createMemoryHistory, createRouter, RouterProvider } from "@tanstack/react-router";
import { fireEvent, render, screen, within } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { afterEach, beforeEach, expect, it, vi } from "vitest";
import { api } from "@/lib/api";
import { clearAuth, setAuth } from "@/lib/auth";
import { router } from "@/router";

beforeEach(() => {
  clearAuth();
  window.localStorage.removeItem("morph.sidebar-collapsed");
  window.localStorage.removeItem("morph.chat-collapsed.recent");
  window.localStorage.removeItem("morph.panel-open.canvas.recent");
  window.localStorage.removeItem("morph.panel-width.chat");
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
  const view = render(
    <QueryClientProvider client={client}>
      <RouterProvider router={testRouter} />
    </QueryClientProvider>,
  );
  return Object.assign(testRouter, { unmount: view.unmount });
}

function mockSession() {
  vi.spyOn(api, "me").mockResolvedValue({ user_id: "tester", username: "tester", role: "user" });
  vi.spyOn(api, "listSessions").mockResolvedValue({
    items: [{ id: "recent", name: "recent", model: "fixture", created_at: 1, updated_at: 2 }],
    limit: 50,
    offset: 0,
    has_more: false,
  });
  vi.spyOn(api, "listMessages").mockResolvedValue({ items: [], limit: 50, has_more: false });
  vi.spyOn(globalThis, "fetch").mockRejectedValue(new Error("No live stream in this fixture"));
  setAuth("fixture-token", "tester");
}

it("hides and restores conversations without replacing the draft and remembers the choice", async () => {
  mockSession();
  const testRouter = mount("/sessions/recent");
  const draft = await screen.findByRole("textbox");
  draft.textContent = "Keep this draft";
  fireEvent.input(draft);
  fireEvent.click(screen.getByRole("button", { name: "Hide conversations" }));
  expect(localStorage.getItem("morph.sidebar-collapsed")).toBe("true");
  expect(
    screen.getByRole("button", { name: "Show conversations" }).getAttribute("aria-expanded"),
  ).toBe("false");
  expect(screen.getByRole("textbox")).toBe(draft);
  expect(draft.textContent).toBe("Keep this draft");
  fireEvent.click(screen.getByRole("button", { name: "Show conversations" }));
  expect(localStorage.getItem("morph.sidebar-collapsed")).toBe("false");
  expect(screen.queryByRole("button", { name: "Show conversations" })).toBeNull();
  expect(screen.getByRole("textbox")).toBe(draft);
  fireEvent.click(screen.getByRole("button", { name: "Hide conversations" }));
  testRouter.unmount();
  mount("/workspace");
  await screen.findByRole("heading", { name: "Your agent workspace is ready" });
  expect(screen.getByRole("button", { name: "Show conversations" })).toBeTruthy();
});

it("collapses Chat past the minimum and restores it from either sidebar layout", async () => {
  mockSession();
  vi.spyOn(api, "listCanvas").mockResolvedValue({ nodes: [] });
  vi.spyOn(api, "canvasRuns").mockResolvedValue({ items: [] });
  vi.spyOn(api, "canvasModels").mockResolvedValue({
    model_catalog: { text: [], image: [], video: [], audio: [] },
    media: [],
  });
  vi.stubGlobal("matchMedia", () => ({ matches: true }));
  const button = (name: string) => screen.getByRole("button", { name });
  const divider = () => screen.getByRole("separator", { name: "Resize conversation and canvas" });
  const view = mount("/sessions/recent");
  const draft = await screen.findByRole("textbox");
  draft.textContent = "Keep this draft";
  fireEvent.input(draft);
  expect(screen.queryByRole("button", { name: "Hide chat" })).toBeNull();
  fireEvent.click(button("Hide conversations"));
  fireEvent.click(button("Canvas"));
  const board = await screen.findByRole("form", { name: "Create with Morph" });
  const handle = divider();
  handle.setPointerCapture = vi.fn();
  const chat = document.getElementById(handle.getAttribute("aria-controls") ?? "");
  const start = Number(handle.getAttribute("aria-valuenow"));
  fireEvent.pointerDown(handle, { clientX: start, isPrimary: true });
  fireEvent.pointerMove(handle, { clientX: 340 });
  expect(handle.getAttribute("aria-valuenow")).toBe("340");
  expect(chat?.hidden).toBe(false);
  fireEvent.pointerMove(handle, { clientX: 300 });
  expect(chat?.hidden).toBe(true);
  fireEvent.pointerMove(handle, { clientX: 335 });
  expect(chat?.hidden).toBe(false);
  fireEvent.pointerMove(handle, { clientX: 300 });
  fireEvent.keyDown(window, { key: "Escape" });
  expect(divider().getAttribute("aria-valuenow")).toBe(String(start));
  expect(localStorage.getItem("morph.chat-collapsed.recent")).toBeNull();
  fireEvent.pointerDown(handle, { clientX: start, isPrimary: true });
  fireEvent.pointerUp(document.body, { clientX: 310 });
  expect(chat?.hidden).toBe(true);
  expect(localStorage.getItem("morph.chat-collapsed.recent")).toBe("true");
  expect(button("Show conversations").nextElementSibling?.contains(button("Show chat"))).toBe(true);
  expect(button("Show chat").getAttribute("aria-controls")).toBe(chat?.id);
  fireEvent.click(button("Show chat"));
  expect(divider().getAttribute("aria-valuenow")).toBe("340");
  expect(chat?.hidden).toBe(false);
  expect(chat?.contains(draft)).toBe(true);
  expect(draft.textContent).toBe("Keep this draft");
  expect(screen.getByRole("form", { name: "Create with Morph" })).toBe(board);
  fireEvent.keyDown(divider(), { key: "ArrowRight" });
  fireEvent.click(button("Hide chat"));
  fireEvent.click(button("Show conversations"));
  expect(button("Show chat").closest("aside")?.id).toBe("session-sidebar");
  view.unmount();
  mount("/sessions/recent");
  fireEvent.click(await screen.findByRole("button", { name: "Show chat" }));
  expect(divider().getAttribute("aria-valuenow")).toBe("340");
  fireEvent.click(button("Hide chat"));
  fireEvent.click(button("Close canvas"));
  expect(screen.queryByRole("button", { name: "Show chat" })).toBeNull();
  expect(screen.getByRole("textbox")).toBeTruthy();
});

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

it("opens language settings from the signed-in name and remembers the override", async () => {
  vi.spyOn(api, "me").mockResolvedValue({ user_id: "tester", username: "tester", role: "user" });
  vi.spyOn(api, "listSessions").mockResolvedValue({
    items: [],
    limit: 50,
    offset: 0,
    has_more: false,
  });
  setAuth("fixture-token", "tester");
  const app = mount("/workspace");
  const user = userEvent.setup();
  await user.click(await screen.findByRole("link", { name: "tester · Settings" }));
  const language = await screen.findByRole("combobox", { name: "Language" });
  expect(app.state.location.pathname).toBe("/settings");
  expect(screen.getByRole("heading", { name: "Settings" })).toBeTruthy();
  expect(screen.getAllByRole("option")).toHaveLength(4);
  await user.selectOptions(language, "English");
  expect(localStorage.getItem("morph_locale")).toBe("en");
  await user.selectOptions(language, "Follow browser");
  expect(localStorage.getItem("morph_locale")).toBeNull();
  app.unmount();
});
