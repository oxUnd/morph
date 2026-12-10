import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { createMemoryHistory, createRouter, RouterProvider } from "@tanstack/react-router";
import { fireEvent, render, screen } from "@testing-library/react";
import { afterEach, beforeEach, expect, it, vi } from "vitest";
import { ApiError, api } from "@/lib/api";
import { clearAuth } from "@/lib/auth";
import type { SharedResponse } from "@/lib/shares";
import { router } from "@/router";
import { SharedResponseContent } from "./share-page";

const id = `shr_${"a".repeat(64)}`;
const snapshot: SharedResponse = {
  content:
    "Public answer\n\n![Portrait](morph-file://output/portrait.png)\n\n[Notes](morph-file://workspace/notes.txt)",
  files: [
    {
      reference: { root: "output", path: "portrait.png" },
      name: "portrait.png",
      mime: "image/png",
      data: "aW1hZ2U=",
      size_bytes: 5,
    },
    {
      reference: { root: "workspace", path: "notes.txt" },
      name: "notes.txt",
      mime: "text/plain",
      data: "bm90ZXM=",
      size_bytes: 5,
    },
  ],
  created_at: 1,
};

beforeEach(() => {
  clearAuth();
  vi.spyOn(api, "publicShare").mockResolvedValue(snapshot);
  vi.spyOn(api, "me");
  vi.spyOn(api, "listSessions");
  vi.spyOn(api, "health");
});
afterEach(() => vi.restoreAllMocks());

function mount(hash = id) {
  const client = new QueryClient({ defaultOptions: { queries: { retry: false, gcTime: 0 } } });
  const testRouter = createRouter({
    routeTree: router.routeTree,
    history: createMemoryHistory({ initialEntries: [`/share#${hash}`] }),
  });
  render(
    <QueryClientProvider client={client}>
      <RouterProvider router={testRouter} />
    </QueryClientProvider>,
  );
  return testRouter;
}

it("opens the fragment-based link without sign-in or private API calls", async () => {
  const testRouter = mount();
  await screen.findByText("Public answer");
  expect(api.publicShare).toHaveBeenCalledWith(id, expect.any(AbortSignal));
  expect(api.me).not.toHaveBeenCalled();
  expect(api.listSessions).not.toHaveBeenCalled();
  expect(api.health).not.toHaveBeenCalled();
  expect(screen.queryByLabelText("Username")).toBeNull();
  expect(screen.queryByRole("textbox", { name: "Message" })).toBeNull();
  expect(screen.queryByRole("button", { name: "Share response" })).toBeNull();
  expect(screen.getByRole("img", { name: "Portrait" }).getAttribute("src")).toBe(
    "data:image/png;base64,aW1hZ2U=",
  );
  const scroll = vi.fn();
  const target = document.getElementById("shared-file-1");
  expect(target).not.toBeNull();
  if (target) target.scrollIntoView = scroll;
  fireEvent.click(screen.getByRole("button", { name: "Notes" }));
  expect(scroll).toHaveBeenCalledOnce();
  expect(testRouter.state.location.hash.replace(/^#/, "")).toBe(id);
});

it("shows unavailable links without revealing account information", async () => {
  vi.mocked(api.publicShare).mockRejectedValue(new ApiError(404, "Not found"));
  mount();
  await screen.findByRole("heading", { name: "This sharing link is unavailable" });
  expect(screen.queryByText("Public answer")).toBeNull();
  expect(api.me).not.toHaveBeenCalled();
});

it("rejects missing or malformed capabilities without fetching", async () => {
  mount("invalid");
  await screen.findByRole("heading", { name: "This sharing link is unavailable" });
  expect(api.publicShare).not.toHaveBeenCalled();
});

it("retries transient public-read failures without entering the sign-in flow", async () => {
  vi.mocked(api.publicShare).mockRejectedValueOnce(new ApiError(429, "Busy"));
  mount();
  await screen.findByRole("heading", { name: "Could not load this shared response" });
  fireEvent.click(screen.getByRole("button", { name: "Retry" }));
  await screen.findByText("Public answer");
  expect(api.me).not.toHaveBeenCalled();
});

it("blocks scripts, external image loads, local paths and executable file previews", () => {
  const view = render(
    <SharedResponseContent
      response={{
        ...snapshot,
        content:
          "<script>alert(1)</script>\n\n![Tracker](https://tracker.invalid/pixel)\n\n![Unknown](file:///private/secret)\n\n[Unsafe](javascript:alert(1))\n\n[Website](https://example.com)\n\n![SVG](morph-file://output/evil.svg)",
        files: [
          {
            reference: { root: "output", path: "evil.svg" },
            name: "evil.svg",
            mime: "image/svg+xml",
            data: "PHN2Zy8+",
            size_bytes: 6,
          },
        ],
      }}
    />,
  );
  expect(view.container.querySelector("script,iframe,form,object,embed")).toBeNull();
  expect(view.container.querySelector("img")).toBeNull();
  expect(view.container.querySelector('a[href^="javascript:"],a[href^="file:"]')).toBeNull();
  expect(screen.getByRole("link", { name: "Website" }).getAttribute("rel")).toContain("noreferrer");
  expect(screen.getByRole("button", { name: "evil.svg" })).toBeTruthy();
});
