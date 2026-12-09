import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { fireEvent, render, screen, waitFor } from "@testing-library/react";
import { afterEach, beforeEach, expect, it, vi } from "vitest";
import type { ManagedFile } from "@/lib/files";
import { FileList } from "./file-list";

const originalScroll = Object.getOwnPropertyDescriptor(HTMLElement.prototype, "scrollTo");
beforeEach(() => {
  vi.spyOn(HTMLElement.prototype, "offsetHeight", "get").mockImplementation(function (
    this: HTMLElement,
  ) {
    return this.hasAttribute("data-file-viewport") ? 480 : 80;
  });
  vi.spyOn(HTMLElement.prototype, "offsetWidth", "get").mockReturnValue(620);
  vi.spyOn(HTMLElement.prototype, "scrollHeight", "get").mockReturnValue(16_000);
  vi.spyOn(HTMLElement.prototype, "clientHeight", "get").mockReturnValue(480);
  Object.defineProperty(HTMLElement.prototype, "scrollTo", {
    configurable: true,
    value(this: HTMLElement, options: ScrollToOptions) {
      this.scrollTop = options.top ?? 0;
      fireEvent.scroll(this);
    },
  });
});
afterEach(() => {
  vi.restoreAllMocks();
  if (originalScroll) Object.defineProperty(HTMLElement.prototype, "scrollTo", originalScroll);
  else Reflect.deleteProperty(HTMLElement.prototype, "scrollTo");
});

it("keeps a bounded row window while scrolling and supports keyboard navigation beyond it", async () => {
  const entries: ManagedFile[] = Array.from({ length: 200 }, (_, index) => ({
    root: "workspace",
    path: `file-${index}.txt`,
    name: `file-${index}.txt`,
    type: "file",
    mime: "text/plain",
    size_bytes: 1,
    modified_at: 1,
  }));
  const select = vi.fn();
  const view = render(
    <QueryClientProvider client={new QueryClient()}>
      <FileList
        sessionId="s"
        entries={entries}
        layout="list"
        onSelect={select}
        onDirectory={vi.fn()}
      />
    </QueryClientProvider>,
  );
  await screen.findByRole("button", { name: "file-0.txt" });
  expect(view.container.querySelectorAll("[data-file-row]").length).toBeLessThan(25);
  expect(screen.queryByRole("button", { name: "file-199.txt" })).toBeNull();
  const first = screen.getByRole("button", { name: "file-0.txt" });
  first.focus();
  fireEvent.keyDown(first, { key: "End" });
  const last = await screen.findByRole("button", { name: "file-199.txt" });
  await waitFor(() => expect(document.activeElement).toBe(last));
  fireEvent.click(last);
  expect(select).toHaveBeenCalledWith(entries[199]);
  fireEvent.keyDown(last, { key: "Home" });
  await waitFor(() =>
    expect(document.activeElement?.getAttribute("aria-label")).toBe("file-0.txt"),
  );
  const viewport = view.container.querySelector("[data-file-viewport]") as HTMLElement;
  viewport.scrollTop = 8_000;
  fireEvent.scroll(viewport);
  await waitFor(() =>
    expect(screen.queryByRole("button", { name: "file-100.txt" })).not.toBeNull(),
  );
  expect(view.container.querySelectorAll("[data-file-row]").length).toBeLessThan(25);
});
