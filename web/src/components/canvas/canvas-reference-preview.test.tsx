import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { fireEvent, render, screen, within } from "@testing-library/react";
import { afterEach, beforeEach, expect, it, vi } from "vitest";
import { api } from "@/lib/api";
import { type CanvasItem, emptyCanvas } from "@/lib/canvas";
import type { CanvasGeneration } from "@/lib/canvas-creative";
import { CanvasReferencePreview } from "./canvas-reference-preview";

const base = { x: 0, y: 0, width: 300, height: 220 };
const note: CanvasItem = {
  ...base,
  id: "n",
  kind: "note",
  title: "Scene",
  text: "## First line\n\n**Second line**\n\n- [Link](https://example.org)\n- ![Still](frame.png)",
};
const generation: CanvasGeneration = {
  ...base,
  id: "g",
  title: "Scene",
  kind: "generation",
  modality: "text",
  prompt: "Write a **script**",
  active_version: "first",
  versions: [
    {
      id: "first",
      created_at: 1,
      text: "| Active scene |\n| --- |\n| Intro |",
      prompt: "First prompt",
    },
    { id: "second", created_at: 2, text: "Another scene", prompt: "Second prompt" },
  ],
};
const url = "/api/sessions/s/files/content?path=still.png";
const asset: Extract<CanvasItem, { kind: "file" }> = {
  ...base,
  id: "f",
  kind: "file",
  file: {
    root: "output",
    path: "still.png",
    name: "still.png",
    type: "file",
    size_bytes: 130,
    modified_at: 1,
    mime: "image/png",
  },
};
beforeEach(() => {
  vi.spyOn(HTMLElement.prototype, "getBoundingClientRect").mockImplementation(
    () => new DOMRect(30, 40, 180, 40),
  );
  vi.spyOn(document.documentElement, "clientWidth", "get").mockReturnValue(1024);
  vi.spyOn(document.documentElement, "clientHeight", "get").mockReturnValue(760);
  vi.stubGlobal(
    "ResizeObserver",
    class {
      observe() {}
      unobserve() {}
      disconnect() {}
    },
  );
  vi.spyOn(api, "fileMeta").mockResolvedValue({ ...asset.file, stream_url: url });
  vi.spyOn(api, "fileMediaInfo").mockResolvedValue({ width: 640, height: 360 });
});
afterEach(() => {
  vi.restoreAllMocks();
  vi.unstubAllGlobals();
});

function setup(item: CanvasItem, owner = true) {
  const onReference = vi.fn();
  const client = new QueryClient();
  const tree = (source: CanvasItem) => (
    <QueryClientProvider client={client}>
      <section data-canvas-control>
        <CanvasReferencePreview
          onReference={onReference}
          source={source}
          sessionId={owner ? "s" : undefined}
          document={{ ...emptyCanvas(), items: [source, asset] }}
        />
      </section>
    </QueryClientProvider>
  );
  const view = render(tree(item));
  const target = screen.getByRole("button", { name: /Go to card:/ });
  fireEvent.pointerOver(target, { pointerType: "mouse" });
  return { target, onReference, update: (source: CanvasItem) => view.rerender(tree(source)) };
}

it("renders read-only Markdown without navigating or loading embedded media", async () => {
  const { target, onReference } = setup(note);
  const preview = await screen.findByRole("dialog", { name: "Preview Scene" });
  expect(preview.closest("[data-canvas-control]")).toBeTruthy();
  const card = within(preview);
  expect(card.getByRole("heading", { level: 2, name: "First line" })).toBeTruthy();
  expect(card.getByText("Second line").tagName).toBe("STRONG");
  expect(card.getAllByRole("listitem")).toHaveLength(2);
  expect(card.getByText("Link")).toBeTruthy();
  expect(card.getByText("Still")).toBeTruthy();
  expect(preview.querySelector("a, img, video")).toBeNull();
  expect(target.hasAttribute("title")).toBe(false);
  fireEvent.pointerDown(preview);
  fireEvent.click(preview);
  expect(onReference).not.toHaveBeenCalled();
  fireEvent.keyDown(document, { key: "Escape" });
  expect(screen.queryByRole("dialog")).toBeNull();
  fireEvent.click(target);
  expect(onReference).toHaveBeenCalledExactlyOnceWith("n");
  expect(api.fileMeta).not.toHaveBeenCalled();
});

it("keeps the preview open when collapsing restores focus to the prompt", async () => {
  render(<textarea />);
  const prompt = screen.getByRole("textbox");
  prompt.focus();
  const { onReference } = setup(note);
  const preview = await screen.findByRole("dialog", { name: "Preview Scene" });
  const expand = within(preview).getByRole("button");
  Object.assign(preview, {
    showModal: () => expand.focus(),
    close: () => prompt.focus(),
    show: vi.fn(),
  });
  fireEvent.click(expand);
  expect(document.activeElement).toBe(expand);
  fireEvent.keyDown(expand, { key: "Escape" });
  expect(screen.getByRole("dialog")).toBe(preview);
  expect(document.activeElement).toBe(prompt);
  fireEvent.keyDown(prompt, { key: "Escape" });
  expect(screen.queryByRole("dialog")).toBeNull();
  expect(onReference).not.toHaveBeenCalled();
});

it("follows the selected text result and labels a prompt used as fallback", async () => {
  const { update } = setup(generation);
  const preview = await screen.findByRole("dialog", { name: "Preview Scene" });
  expect(within(preview).getByRole("columnheader", { name: "Active scene" })).toBeTruthy();
  expect(preview.textContent).not.toContain("Write a");
  update({ ...generation, active_version: "second" });
  expect(preview.textContent).toContain("Another scene");
  update({ ...generation, versions: [], active_version: undefined });
  expect(within(preview).getByText("Prompt")).toBeTruthy();
  expect(within(preview).getByText("script").tagName).toBe("STRONG");
  expect(preview.textContent).toContain("Write a script");
  expect(api.fileMeta).not.toHaveBeenCalled();
});

it("previews the active output but navigates to its generating card", async () => {
  const { target, onReference } = setup({
    ...generation,
    modality: "image",
    versions: [{ id: "first", created_at: 1, file_id: asset.id, prompt: "Image" }],
  });
  const card = await screen.findByRole("dialog", { name: "File preview" });
  const preview = await within(card).findByRole("img");
  expect(preview.getAttribute("src")).toBe(url);
  expect(target.querySelector("img")?.parentElement?.classList).toContain("[&_img]:object-cover");
  expect(preview.classList).toContain("object-contain");
  expect(onReference).not.toHaveBeenCalled();
  fireEvent.click(target);
  expect(onReference).toHaveBeenCalledExactlyOnceWith("g");
});

it("keeps shared media out of private thumbnail and preview requests", () => {
  const { target } = setup(asset, false);
  expect(target.closest("[data-hover-preview-trigger]")).toBeNull();
  expect(api.fileMeta).not.toHaveBeenCalled();
  expect(api.fileMediaInfo).not.toHaveBeenCalled();
});
