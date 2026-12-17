import { act, fireEvent, render, screen } from "@testing-library/react";
import { useState, useSyncExternalStore } from "react";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { api } from "@/lib/api";
import type { CanvasItem } from "@/lib/canvas";
import { canvasFragment, clipboardFormats } from "@/lib/canvas-clipboard";
import { CanvasContext } from "@/lib/canvas-context";
import { CanvasStore } from "@/lib/canvas-store";
import { ThumbnailCache } from "@/lib/thumbnail-cache";
import { generationSheetPosition } from "./canvas-generation-sheet";
import { selectionToolbarPosition } from "./canvas-selection-toolbar";
import { CanvasViewport } from "./canvas-viewport";

vi.mock("@/lib/api", () => ({
  api: { listCanvas: vi.fn(), copyCanvasFiles: vi.fn() },
  errorMessage: (error: Error) => error.message,
}));
vi.mock("@/lib/auth", () => ({ getToken: () => "owner" }));
vi.mock("@/components/files/file-thumbnail", () => ({ FileThumbnail: () => null }));
vi.mock("./canvas-file", () => ({ CanvasFile: () => null }));
const drawGeneration = vi.hoisted(() => vi.fn(() => null));
vi.mock("./canvas-generation", () => ({ CanvasGeneration: drawGeneration }));
const note: CanvasItem = {
  id: "brief",
  kind: "note",
  text: "Creative direction",
  x: 0,
  y: 0,
  width: 280,
  height: 220,
};

function TestCanvas({ store }: { store: CanvasStore }) {
  const state = useSyncExternalStore(store.subscribe, store.getSnapshot);
  const [selected, select] = useState<string[]>([]);
  return (
    <CanvasViewport
      sessionId={store.sessionId}
      store={store}
      items={state.document.items}
      selectionToolbar={<span>Selection actions</span>}
      selected={selected}
      onSelect={select}
      fitVersion={0}
      visible
    />
  );
}
async function setup() {
  const store = new CanvasStore("session");
  await store.load();
  render(<TestCanvas store={store} />);
  return {
    store,
    area: screen.getByRole("application", { name: "Creative canvas" }),
    header: screen.getByRole("button", { name: "Select note" }),
  };
}
beforeEach(() => {
  localStorage.removeItem("morph.canvas.view.session");
  vi.useFakeTimers();
  vi.mocked(api.listCanvas).mockResolvedValue({
    nodes: [
      { id: "board", meta: { format: "morph.canvas", version: 1, items: [note] }, updated_at: 1 },
    ],
  });
  vi.spyOn(Element.prototype, "getBoundingClientRect").mockReturnValue({
    width: 900,
    height: 700,
    left: 0,
    top: 0,
    right: 900,
    bottom: 700,
    x: 0,
    y: 0,
    toJSON() {},
  });
  vi.stubGlobal("PointerEvent", MouseEvent);
  vi.stubGlobal("ResizeObserver", undefined);
  HTMLElement.prototype.setPointerCapture = vi.fn();
  HTMLElement.prototype.hasPointerCapture = vi.fn(() => false);
});
afterEach(() => {
  vi.clearAllTimers();
  vi.useRealTimers();
  vi.restoreAllMocks();
  vi.unstubAllGlobals();
});

describe("generation sheet positioning", () => {
  const card = { x: 200, y: 200, width: 360, height: 440 };
  it("tracks the card in screen space without scaling the editor", () => {
    const pane = { width: 1700, height: 1300 };
    const position = (zoom: number) =>
      generationSheetPosition(card, { x: 480, y: 80, zoom }, pane, false, true);
    expect(position(0.25)).toEqual({ width: 960, height: 250, left: 95, top: 254 });
    expect(position(1)).toEqual({ width: 960, height: 250, left: 380, top: 734 });
    expect(position(3)).toEqual({ width: 960, height: 250, left: 724, top: 374 });
  });
  it("leaves the selection toolbar accessible above a video preview when space permits", () => {
    const view = { x: 0, y: 142, zoom: 1 };
    const pane = { width: 850, height: 900 };
    const pos = generationSheetPosition(card, view, pane, false, true, true, true);
    expect(pos.top).toBeGreaterThanOrEqual(view.y + card.y);
    expect(pos.height).toBeGreaterThanOrEqual(430);
    expect(pos.top + pos.height).toBeLessThanOrEqual(pane.height - 56);
  });
  it("keeps both sizes reachable on narrow canvases", () => {
    for (const large of [false, true]) {
      const pane = { width: 315, height: 344 };
      const pos = generationSheetPosition(card, { x: -800, y: 440, zoom: 2 }, pane, large, true);
      expect(pos.left).toBe(8);
      expect(pos.width).toBe(299);
      expect(pos.top).toBeGreaterThanOrEqual(8);
      expect(pos.top + pos.height).toBeLessThanOrEqual(pane.height - 56);
    }
  });
});

describe("floating selection toolbar", () => {
  const pane = { width: 900, height: 700 };
  const bar = { width: 280, height: 34 };
  const box = { x: 100, y: 100, width: 400, height: 200 };
  const position = (x: number, y: number, zoom = 1) =>
    selectionToolbarPosition(box, { x, y, zoom }, pane, bar);
  it("anchors to the projected top center with a constant screen gap", () => {
    expect(position(0, 0)).toEqual({ left: 160, top: 54 });
    expect(position(-60, -30, 2)).toEqual({ left: 400, top: 124 });
  });
  it("flips below, stays in the pane and hides outside the viewport", () => {
    expect(position(-200, -80)).toEqual({ left: 8, top: 232 });
    expect(position(550, -100)).toEqual({ left: 612, top: 212 });
    expect(position(0, -300)).toBeNull();
    expect(position(800, 0)).toBeNull();
    expect(position(0, -120, 1.2)).toEqual({ left: 220, top: 252 });
    const tall = { x: 20, y: 0, width: 360, height: 690 };
    const view = { x: 0, y: 0, zoom: 1 };
    expect(selectionToolbarPosition(tall, view, pane, bar)).toEqual({ left: 392, top: 8 });
    expect(selectionToolbarPosition(tall, { ...view, x: 480 }, pane, bar)).toEqual({
      left: 208,
      top: 8,
    });
    const full = { ...tall, width: 860 };
    expect(selectionToolbarPosition(full, view, pane, bar)).toEqual({ left: 310, top: 644 });
  });
  it("hides while moving and follows the card on release and undo", async () => {
    const { area, header, store } = await setup();
    fireEvent.pointerDown(header, { button: 0, clientX: 100, clientY: 100 });
    const bar = screen.getByRole("toolbar", { name: "Selected canvas items" });
    const top = Number.parseFloat(bar.style.top);
    fireEvent.pointerMove(area, { clientX: 150, clientY: 160 });
    expect(bar.style.visibility).toBe("hidden");
    fireEvent.pointerUp(area, { clientX: 150, clientY: 160 });
    expect(bar.style.visibility).toBe("");
    expect(Number.parseFloat(bar.style.top)).toBeCloseTo(top + 60);
    act(() => store.undo());
    expect(Number.parseFloat(bar.style.top)).toBeCloseTo(top);
  });
});

describe("canvas interaction", () => {
  it("restores the local view per session even when leaving before the save delay", async () => {
    const store = new CanvasStore("session");
    await store.load();
    localStorage.setItem("morph.canvas.view.session", '{"x":4,"y":2,"zoom":99}');
    const first = render(<TestCanvas store={store} />);
    const area = screen.getByRole("application");
    const world = area.querySelector<HTMLElement>("[data-canvas-world]") as HTMLElement;
    expect(world.dataset.zoom).toBe("1");
    fireEvent.keyDown(area, { key: "0" });
    expect(world.dataset.zoom).toBe("1.5");
    fireEvent.wheel(area, { deltaX: 73, deltaY: 40 });
    const remembered = world.style.transform;
    first.unmount();
    const other = new CanvasStore("other");
    await other.load();
    const second = render(<TestCanvas store={other} />);
    expect(second.container.querySelector<HTMLElement>("[data-canvas-world]")?.dataset.zoom).toBe(
      "1",
    );
    second.unmount();
    localStorage.removeItem("morph.canvas.view.other");
    const last = render(<TestCanvas store={store} />);
    expect(last.container.querySelector<HTMLElement>("[data-canvas-world]")?.style.transform).toBe(
      remembered,
    );
    expect(store.getSnapshot().dirty).toBe(false);
  });

  it("keeps a selected card clear of a new side pane after pointer release", async () => {
    let resize!: (width: number) => void;
    vi.stubGlobal(
      "ResizeObserver",
      class {
        constructor(private callback: ResizeObserverCallback) {}
        observe(element: Element) {
          if (element.getAttribute("aria-label") === "Creative canvas")
            resize = (width) =>
              this.callback(
                [{ target: element, contentRect: { width, height: 700 } } as ResizeObserverEntry],
                this,
              );
        }
        disconnect() {}
        unobserve() {}
      },
    );
    const { area, header, store } = await setup();
    act(() => resize(900));
    const world = area.querySelector<HTMLElement>("[data-canvas-world]") as HTMLElement;
    const initial = world.style.transform;
    fireEvent.pointerDown(header, { button: 0, clientX: 300, clientY: 200 });
    act(() => resize(540));
    expect(world.style.transform).toBe(initial);
    fireEvent.pointerUp(area, { clientX: 300, clientY: 200 });
    expect(world.style.transform).toBe("translate(244px, 240px) scale(1)");
    const adjusted = world.style.transform;
    act(() => resize(900));
    expect(world.style.transform).toBe(adjusted);
    act(() => resize(300));
    expect(world.style.transform).toBe(adjusted);
    expect(store.getSnapshot().document.items).toEqual([note]);
    expect(store.getSnapshot().dirty).toBe(false);
  });

  it("registers wheel cancellation on a hit-tested layout box", async () => {
    const listen = vi.spyOn(HTMLElement.prototype, "addEventListener");
    const { area } = await setup();
    const surface = area.closest("[data-canvas-viewport]");
    expect(surface?.classList.contains("flex")).toBe(true);
    expect(surface?.classList.contains("contents")).toBe(false);
    expect(
      listen.mock.calls.some(
        ([type, , opts], i) =>
          listen.mock.contexts[i] === surface &&
          type === "wheel" &&
          typeof opts === "object" &&
          opts?.capture &&
          opts.passive === false,
      ),
    ).toBe(true);
  });

  it("owns WebKit pinch sequences only when started over the canvas", async () => {
    const { area, header, store } = await setup();
    const world = area.querySelector("[data-canvas-world]") as HTMLElement;
    const initial = Number(world.dataset.zoom);
    const send = (target: Element, type: string, scale: number) =>
      fireEvent(
        target,
        Object.assign(
          new MouseEvent(type, { bubbles: true, cancelable: true, clientX: 180, clientY: 210 }),
          { scale },
        ),
      );
    expect(send(document.body, "gesturestart", 1)).toBe(true);
    expect(send(header, "gesturechange", 1.5)).toBe(true);
    expect(Number(world.dataset.zoom)).toBe(initial);
    expect(send(header, "gesturestart", 1)).toBe(false);
    expect(send(area, "gesturechange", 1.2)).toBe(false);
    expect(fireEvent.wheel(header, { ctrlKey: true, deltaY: -30, cancelable: true })).toBe(false);
    expect(Number(world.dataset.zoom)).toBeCloseTo(initial * 1.2);
    expect(send(document.body, "gesturechange", 0.8)).toBe(false);
    expect(Number(world.dataset.zoom)).toBeCloseTo(initial * 0.8);
    expect(send(document.body, "gestureend", 0.8)).toBe(false);
    expect(send(document.body, "gesturechange", 1)).toBe(true);
    expect(store.getSnapshot().dirty).toBe(false);
  });
  it("scopes browser zoom shortcuts to canvas focus and reuses toolbar levels", async () => {
    const { area, header } = await setup();
    const world = area.querySelector("[data-canvas-world]") as HTMLElement;
    expect(fireEvent.keyDown(header, { key: "0", metaKey: true })).toBe(false);
    expect(world.dataset.zoom).toBe("1");
    expect(fireEvent.keyDown(area, { key: "=", metaKey: true })).toBe(false);
    expect(world.dataset.zoom).toBe("2");
    expect(fireEvent.keyDown(area, { key: "-", ctrlKey: true })).toBe(false);
    expect(world.dataset.zoom).toBe("1");
    expect(fireEvent.keyDown(document.body, { key: "+", metaKey: true })).toBe(true);
    expect(world.dataset.zoom).toBe("1");
  });

  it("keeps trackpad panning across controls, scrollable prompts and connection paths", async () => {
    const { area, header } = await setup();
    const world = area.querySelector("[data-canvas-world]") as HTMLElement;
    const card = document.createElement("div");
    card.setAttribute("data-canvas-control", "");
    const prompt = document.createElement("textarea");
    prompt.style.overflowY = "auto";
    Object.defineProperties(prompt, { scrollHeight: { value: 500 }, clientHeight: { value: 80 } });
    card.append(prompt);
    world.append(card);
    const wire = document.createElementNS("http://www.w3.org/2000/svg", "path");
    wire.setAttribute("data-canvas-control", "");
    world.append(wire);
    prompt.addEventListener("wheel", (event) => event.stopPropagation());
    for (const target of [area, header, card, wire, prompt]) {
      const before = world.style.transform;
      expect(fireEvent.wheel(target, { deltaX: 20, deltaY: 3, cancelable: true })).toBe(false);
      expect(world.style.transform).not.toBe(before);
    }
    expect(fireEvent.wheel(prompt, { deltaY: 12, cancelable: true })).toBe(false);
    vi.advanceTimersByTime(250);
    const before = world.style.transform;
    expect(fireEvent.wheel(prompt, { deltaY: 10, cancelable: true })).toBe(true);
    expect(world.style.transform).toBe(before);
    expect(fireEvent.wheel(prompt, { deltaX: -18, cancelable: true })).toBe(false);
    expect(world.style.transform).not.toBe(before);
  });

  it("starts a pan and zoom over a card control without requiring an empty spot", async () => {
    const { area, header } = await setup();
    header.setAttribute("data-canvas-control", "");
    const world = area.querySelector("[data-canvas-world]") as HTMLElement;
    const before = world.style.transform;
    expect(fireEvent.wheel(header, { deltaX: -21, cancelable: true })).toBe(false);
    expect(world.style.transform).not.toBe(before);
    const zoom = world.dataset.zoom;
    expect(fireEvent.wheel(header, { metaKey: true, deltaY: -12, cancelable: true })).toBe(false);
    expect(world.dataset.zoom).not.toBe(zoom);
  });

  it("copies selected cards across canvases, offsets repeated paste and undoes each paste once", async () => {
    const { area, header, store } = await setup();
    fireEvent.pointerDown(header, { button: 0, clientX: 10, clientY: 10 });
    fireEvent.pointerUp(area, { clientX: 10, clientY: 10 });
    const formats: Record<string, string> = {};
    const clipboardData = {
      setData: (type: string, value: string) => {
        formats[type] = value;
      },
      getData: (type: string) => formats[type] ?? "",
    };
    fireEvent.copy(area, { clipboardData });
    expect(formats["text/plain"]).toBe(note.text);
    await act(async () => {
      fireEvent.paste(area, { clipboardData });
    });
    expect(store.getSnapshot().document.items).toHaveLength(2);
    const first = store.getSnapshot().document.items[1];
    expect(first.id).not.toBe(note.id);
    await act(async () => {
      fireEvent.paste(area, { clipboardData });
    });
    expect(store.getSnapshot().document.items[2].x).toBe(first.x + 24);
    fireEvent.keyDown(area, { key: "z", ctrlKey: true });
    expect(store.getSnapshot().document.items).toHaveLength(2);
    fireEvent.keyDown(area, { key: "z", ctrlKey: true });
    expect(store.getSnapshot().document.items).toHaveLength(1);
    fireEvent.keyDown(area, { key: "z", ctrlKey: true, shiftKey: true });
    expect(store.getSnapshot().document.items).toHaveLength(2);
    expect(api.copyCanvasFiles).not.toHaveBeenCalled();
  });

  it("leaves text editing native and keeps the canvas unchanged when media transfer fails", async () => {
    const { area, header, store } = await setup();
    const source = { format: "morph.canvas" as const, version: 1 as const, items: [note] };
    const value = canvasFragment(source, [note.id], "other-session", window.location.origin);
    const formats = clipboardFormats(value);
    const clipboardData = { getData: (type: string) => formats[type] ?? "", setData: vi.fn() };
    fireEvent.doubleClick(header);
    const input = screen.getByRole("textbox", { name: "Edit canvas note" });
    fireEvent.paste(input, { clipboardData });
    fireEvent.copy(input, { clipboardData });
    expect(store.getSnapshot().document.items).toHaveLength(1);
    expect(clipboardData.setData).not.toHaveBeenCalled();
    fireEvent.keyDown(input, { key: "Escape" });
    const file: CanvasItem = {
      ...note,
      kind: "file",
      id: "media",
      file: {
        root: "output",
        path: "scene.png",
        name: "scene.png",
        type: "file",
        mime: "image/png",
        size_bytes: 12,
        modified_at: 1,
      },
    };
    const media = canvasFragment(
      { ...source, items: [file] },
      [file.id],
      "other-session",
      window.location.origin,
    );
    const transfer = clipboardFormats(media);
    vi.mocked(api.copyCanvasFiles).mockRejectedValueOnce(new Error("Source file changed"));
    await act(async () => {
      fireEvent.paste(area, { clipboardData: { getData: (type: string) => transfer[type] ?? "" } });
    });
    expect(api.copyCanvasFiles).toHaveBeenCalledWith("session", "other-session", [
      { id: file.id, source_id: file.id, file: file.file },
    ]);
    expect(store.getSnapshot().document.items).toHaveLength(1);
    expect(screen.getByText("Source file changed")).toBeTruthy();
  });

  it("uses the same title bar for files, notes, frames and generation cards", async () => {
    const items = [
      note,
      {
        ...note,
        id: "file",
        kind: "file",
        x: 300,
        file: {
          root: "output",
          path: "clip.mp4",
          name: "clip.mp4",
          type: "file",
          mime: "video/mp4",
          size_bytes: 200,
          modified_at: 1,
        },
      },
      {
        ...note,
        id: "task",
        kind: "generation",
        modality: "video",
        prompt: "Move",
        x: 600,
        width: 360,
      },
      { ...note, id: "frame", kind: "frame", title: "Scene", y: 300 },
    ];
    vi.mocked(api.listCanvas).mockResolvedValue({
      nodes: [{ id: "board", updated_at: 1, meta: { format: "morph.canvas", version: 1, items } }],
    });
    const { area, header } = await setup();
    for (const item of items) {
      const title = area.querySelector<HTMLElement>(`[data-canvas-item="${item.id}"] > button`);
      expect(title?.style.height).toBe("32px");
      expect(title?.style.fontSize).toBe("12px");
      expect(title?.className).toBe(header.className);
      expect(title?.querySelector("svg")?.classList.contains("size-4")).toBe(true);
    }
  });

  it("selects and disconnects one of two connections sharing an arrow in one undo step", async () => {
    const target: CanvasItem = {
      id: "target",
      kind: "generation",
      modality: "text",
      title: "Target",
      prompt: "Draft",
      x: 600,
      y: 0,
      width: 280,
      height: 220,
    };
    const edge = { id: "edge", source: note.id, target: target.id, role: "style", strength: 0.5 };
    const other = { ...target, id: "other", title: "Other", x: 0, y: 300 };
    const sibling = { id: "sibling", source: other.id, target: target.id };
    vi.mocked(api.listCanvas).mockResolvedValue({
      nodes: [
        {
          id: "board",
          updated_at: 1,
          meta: {
            format: "morph.canvas",
            version: 1,
            items: [note, other, target],
            edges: [edge, sibling],
          },
        },
      ],
    });
    const { store, area, header } = await setup();
    const wires = area.querySelector('svg[aria-label="Workflow connections"]');
    expect(wires?.querySelectorAll("polygon")).toHaveLength(1);
    expect(wires?.querySelectorAll('path[role="button"]')).toHaveLength(2);
    fireEvent.pointerDown(header, { button: 0 });
    fireEvent.pointerUp(area);
    expect(wires?.querySelector('g[opacity="0.12"]')).toBeTruthy();
    expect(wires?.querySelector("polygon")?.getAttribute("opacity")).toBe("1");
    const before = structuredClone(store.getSnapshot().document.items);
    fireEvent.click(
      screen.getByRole("button", { name: "Connection: Creative direction → Target · style · 50%" }),
    );
    expect(screen.getByRole("region", { name: "Selected connection" })).toBeTruthy();
    expect(screen.getByText("style · 50% intent strength")).toBeTruthy();
    fireEvent.click(screen.getByRole("button", { name: "Disconnect selected connection" }));
    expect(store.getSnapshot().document.edges).toEqual([sibling]);
    act(() => store.undo());
    expect(store.getSnapshot().document.edges).toEqual([edge, sibling]);
    expect(store.getSnapshot().document.items).toEqual(before);
  });

  it("supports keyboard connection inspection and denies disconnect for viewers", async () => {
    const target: CanvasItem = {
      id: "target",
      kind: "generation",
      modality: "text",
      title: "Target",
      prompt: "Draft",
      x: 600,
      y: 0,
      width: 280,
      height: 220,
    };
    const edge = { id: "edge", source: note.id, target: target.id };
    vi.mocked(api.listCanvas).mockResolvedValue({
      role: "viewer",
      nodes: [
        {
          id: "board",
          updated_at: 1,
          meta: { format: "morph.canvas", version: 1, items: [note, target], edges: [edge] },
        },
      ],
    });
    const { store } = await setup();
    fireEvent.keyDown(
      screen.getByRole("button", { name: "Connection: Creative direction → Target · reference" }),
      { key: "Enter" },
    );
    const disconnect = screen.getByRole("button", { name: "Disconnect selected connection" });
    expect(disconnect).toHaveProperty("disabled", true);
    fireEvent.click(disconnect);
    expect(store.getSnapshot().document.edges).toEqual([edge]);
    fireEvent.keyDown(screen.getByRole("region", { name: "Selected connection" }), {
      key: "Escape",
    });
    expect(screen.queryByRole("region", { name: "Selected connection" })).toBeNull();
  });

  it("offers a connected Agent task from a note without changing the source", async () => {
    const { store, header } = await setup();
    fireEvent.contextMenu(header, { clientX: 300, clientY: 200 });
    fireEvent.click(screen.getByRole("menuitem", { name: "Ask Agent" }));
    const doc = store.getSnapshot().document;
    expect(doc.items[0]).toEqual(note);
    expect(doc.items[1]).toMatchObject({
      settings: { operation: "agent" },
      prompt: "",
      status: "idle",
    });
    expect(doc.edges).toMatchObject([{ source: note.id, target: doc.items[1].id }]);
  });
  it("offers audio editing when dragging a soundtrack onto a finished video", async () => {
    const { area, store } = await setup();
    const video: CanvasItem = {
      kind: "generation",
      title: "Picture",
      id: "main",
      modality: "video",
      prompt: "Film",
      x: 350,
      y: 0,
      width: 220,
      height: 200,
      versions: [{ id: "v", file_id: "clip", created_at: 1, prompt: "Film" }],
      active_version: "v",
    };
    const audio: CanvasItem = {
      kind: "generation",
      title: "Sound",
      id: "sound",
      modality: "audio",
      prompt: "Piano",
      x: 0,
      y: 0,
      width: 220,
      height: 200,
    };
    act(() => store.edit([video, audio]));
    const world = area.querySelector("[data-canvas-world]") as HTMLElement;
    const [x, y, zoom] = world.style.transform.match(/-?[\d.]+/g)?.map(Number) ?? [];
    fireEvent.pointerDown(screen.getByRole("button", { name: "Connect from Sound" }), {
      button: 0,
      pointerId: 1,
    });
    const end = { clientX: x + 365 * zoom, clientY: y + 40 * zoom, pointerId: 1 };
    fireEvent.pointerMove(area, end);
    fireEvent.pointerUp(area, end);
    expect(screen.getByRole("menuitem", { name: "Connect as reference" })).toBeTruthy();
    fireEvent.click(screen.getByRole("menuitem", { name: "Replace audio" }));
    const doc = store.getSnapshot().document;
    expect(doc.items[2]).toMatchObject({
      modality: "video",
      settings: { operation: "replace_audio" },
    });
    expect(doc.edges).toMatchObject([
      { source: "main", role: "subject" },
      { source: "sound", role: "reference" },
    ]);
  });

  it("connects the entire editable selection to one existing target or new draft in one undo", async () => {
    const { area, store } = await setup();
    const other = { ...note, id: "style", y: 300, title: "Style" };
    const target: CanvasItem = {
      kind: "generation",
      id: "target",
      title: "Target",
      modality: "image",
      prompt: "",
      x: 480,
      y: 0,
      width: 220,
      height: 200,
    };
    act(() => store.edit([note, other]));
    fireEvent.keyDown(area, { key: "a", ctrlKey: true });
    const port = () => screen.getByRole("button", { name: "Connect 2 selected cards" });
    expect(port()).toBeTruthy();
    act(() => store.edit([note, { ...other, locked: true }]));
    expect(screen.queryByRole("button", { name: "Connect 2 selected cards" })).toBeNull();
    act(() => store.edit([note, other, target]));
    function draw(x: number) {
      const world = area.querySelector<HTMLElement>("[data-canvas-world]");
      const [left, top, zoom] = world?.style.transform.match(/-?[\d.]+/g)?.map(Number) ?? [];
      fireEvent.pointerDown(port(), { button: 0, pointerId: 1 });
      const end = { clientX: left + x * zoom, clientY: top + 55 * zoom, pointerId: 1 };
      fireEvent.pointerMove(area, end);
      fireEvent.pointerUp(area, end);
    }
    draw(500);
    const edges = (id: string) => [note, other].map(({ id: source }) => ({ source, target: id }));
    expect(store.getSnapshot().document.edges).toMatchObject(edges("target"));
    fireEvent.keyDown(area, { key: "z", ctrlKey: true });
    expect(store.getSnapshot().document.edges ?? []).toHaveLength(0);
    fireEvent.keyDown(area, { key: "a", ctrlKey: true });
    fireEvent.pointerDown(screen.getByRole("button", { name: "Select Target" }), {
      button: 0,
      shiftKey: true,
    });
    draw(750);
    fireEvent.click(screen.getByRole("menuitem", { name: "New video step" }));
    const doc = store.getSnapshot().document;
    expect(doc.items).toHaveLength(4);
    expect(doc.items[3]).toMatchObject({ modality: "video", status: "idle" });
    expect(doc.edges).toMatchObject(edges(doc.items[3].id));
    fireEvent.keyDown(area, { key: "z", ctrlKey: true });
    expect(store.getSnapshot().document.items).toHaveLength(3);
    expect(store.getSnapshot().document.edges ?? []).toHaveLength(0);
  });

  it("draws a connection to a step, then creates one on empty space without running it", async () => {
    const { area, store } = await setup();
    const target: CanvasItem = {
      kind: "generation",
      title: "Target",
      id: "target",
      modality: "text",
      prompt: "",
      x: 350,
      y: 0,
      width: 220,
      height: 200,
    };
    act(() => store.edit([note, target]));
    const world = area.querySelector("[data-canvas-world]") as HTMLElement;
    const [x, y, zoom] = world.style.transform.match(/-?[\d.]+/g)?.map(Number) ?? [];
    const port = screen.getByRole("button", { name: /Connect from Creative direction/ });
    const draw = (offset: number) => {
      fireEvent.pointerDown(port, { button: 0, pointerId: 1 });
      const end = { clientX: x + offset * zoom, clientY: y + 40 * zoom, pointerId: 1 };
      fireEvent.pointerMove(area, end);
      fireEvent.pointerUp(area, end);
    };
    draw(365);
    expect(store.getSnapshot().document.edges).toMatchObject([
      { source: note.id, target: target.id },
    ]);
    draw(640);
    expect(screen.queryByRole("menuitem", { name: "Extract video depth" })).toBeNull();
    fireEvent.click(screen.getByRole("menuitem", { name: "New video step" }));
    expect(store.getSnapshot().document.items[2]).toMatchObject({
      modality: "video",
      x: 640,
      status: "idle",
    });
    expect(store.getSnapshot().document.edges).toHaveLength(2);
    fireEvent.keyDown(area, { key: "z", ctrlKey: true });
    expect(store.getSnapshot().document.items).toHaveLength(2);
    expect(store.getSnapshot().document.edges).toHaveLength(1);
  });

  it("groups via shortcuts and Alt-drags a copy in one undo step", async () => {
    const { area, header, store } = await setup();
    fireEvent.pointerDown(header, { button: 0 });
    fireEvent.pointerUp(area);
    fireEvent.keyDown(area, { key: "g", ctrlKey: true });
    expect(store.getSnapshot().document.items[1].kind).toBe("frame");
    fireEvent.keyDown(area, { key: "G", ctrlKey: true, shiftKey: true });
    expect(store.getSnapshot().document.items).toEqual([note]);
    fireEvent.pointerDown(header, { button: 0, clientX: 0, clientY: 0, altKey: true });
    fireEvent.pointerMove(area, { clientX: 150, clientY: 60, altKey: true });
    fireEvent.pointerUp(area, { clientX: 150, clientY: 60, altKey: true });
    const items = store.getSnapshot().document.items;
    expect(items).toHaveLength(2);
    expect(items[0]).toEqual(note);
    expect(items[1]).toMatchObject({ x: 150, y: 60 });
    fireEvent.keyDown(area, { key: "z", ctrlKey: true });
    expect(store.getSnapshot().document.items).toEqual([note]);
  });
  it("moves connection endpoints to facing edges during a drag without reversing dependencies", async () => {
    const target: CanvasItem = {
      id: "target",
      title: "Target",
      kind: "generation",
      modality: "text",
      prompt: "Draft",
      x: 600,
      y: 0,
      width: 280,
      height: 220,
    };
    const edge = { id: "edge", source: note.id, target: target.id };
    vi.mocked(api.listCanvas).mockResolvedValue({
      nodes: [
        {
          id: "board",
          updated_at: 1,
          meta: { format: "morph.canvas", version: 1, items: [note, target], edges: [edge] },
        },
      ],
    });
    const { area, header, store } = await setup();
    const zoom = Number(area.querySelector("[data-zoom]")?.getAttribute("data-zoom"));
    const path = () =>
      area.querySelector('svg[aria-label="Workflow connections"] path')?.getAttribute("d");
    expect(path()).toBe("M280 110 C434 110,434 110,588 110 L592 110");
    fireEvent.pointerDown(header, { button: 0, clientX: 100, clientY: 100 });
    fireEvent.pointerMove(area, { clientX: 100 + 1000 * zoom, clientY: 100 });
    expect(path()).toBe("M1000 110 C946 110,946 110,892 110 L888 110");
    expect(store.getSnapshot().document.items[0].x).toBe(0);
    fireEvent.pointerUp(area, { clientX: 100 + 1000 * zoom, clientY: 100 });
    expect(store.getSnapshot().document.items[0].x).toBeCloseTo(1000);
    expect(store.getSnapshot().document.edges).toEqual([edge]);
  });

  it.each([true, false])(
    "uses the release coordinates on the first drag (intermediate move=%s)",
    async (intermediate) => {
      const { area, header, store } = await setup();
      fireEvent.pointerDown(header, { button: 0, clientX: 300, clientY: 250 });
      if (intermediate) fireEvent.pointerMove(area, { clientX: 307, clientY: 255 });
      fireEvent.pointerUp(area, { clientX: 368, clientY: 300 });
      fireEvent.pointerMove(area, { clientX: 410, clientY: 315 });
      expect(store.getSnapshot().document.items[0]).toMatchObject({ x: 68, y: 50 });
      act(() => store.undo());
      expect(store.getSnapshot().document.items[0]).toEqual(note);
    },
  );

  it("moves in world coordinates and records one undo step per completed drag", async () => {
    const { area, header, store } = await setup();
    const zoom = Number(area.querySelector("[data-zoom]")?.getAttribute("data-zoom"));
    fireEvent.pointerDown(header, { button: 0, clientX: 300, clientY: 250 });
    fireEvent.pointerMove(area, { clientX: 330, clientY: 265 });
    fireEvent.pointerMove(area, { clientX: 360, clientY: 280 });
    expect(store.getSnapshot().document.items[0].x).toBe(0);
    fireEvent.pointerUp(area, { clientX: 360, clientY: 280 });
    expect(store.getSnapshot().document.items[0].x).toBe(60 / zoom);
    expect(store.getSnapshot().document.items[0].y).toBe(30 / zoom);
    fireEvent.keyDown(area, { key: "z", ctrlKey: true });
    expect(store.getSnapshot().document.items).toEqual([note]);
    expect(store.getSnapshot().canUndo).toBe(false);
  });

  it("moves enclosed notes with a frame without assigning groups or capturing overlaps", async () => {
    const { area, store } = await setup();
    const frame = {
      kind: "frame",
      title: "Seedream",
      id: "frame",
      x: 1544,
      y: 7,
      width: 640,
      height: 480,
    } as const;
    const first = { ...note, x: 1677, y: 67, height: 180 };
    const second = { ...first, id: "example", x: 1678, y: 271 };
    const items = [
      first,
      second,
      frame,
      { ...first, id: "member", group: frame.id, x: 2300 },
      { ...first, id: "locked", locked: true },
      { ...first, id: "partial", x: 2000 },
      { ...first, id: "other", group: "outside" },
      { ...frame, id: "outside", title: "Other", x: 0 },
    ];
    act(() => store.edit(items));
    const handle = screen.getByRole("button", { name: "Select frame Seedream" });
    const zoom = Number(area.querySelector("[data-zoom]")?.getAttribute("data-zoom"));
    fireEvent.pointerDown(handle, { button: 0, clientX: 100, clientY: 100 });
    fireEvent.pointerMove(area, { clientX: 100 + 320 * zoom, clientY: 100 + 40 * zoom });
    fireEvent.pointerUp(area, { clientX: 100 + 320 * zoom, clientY: 100 + 40 * zoom });
    const moved = store.getSnapshot().document.items;
    items.forEach((item, index) => {
      expect(moved[index]).toEqual(index < 4 ? { ...item, x: item.x + 320, y: item.y + 40 } : item);
    });
    fireEvent.keyDown(area, { key: "z", ctrlKey: true });
    expect(store.getSnapshot().document.items).toEqual(items);
    fireEvent.keyDown(area, { key: "ArrowRight" });
    expect(store.getSnapshot().document.items[0].x).toBe(first.x + 1);
    fireEvent.keyDown(area, { key: "Delete" });
    expect(store.getSnapshot().document.items.map((item) => item.id)).toEqual([
      first.id,
      second.id,
      "locked",
      "partial",
      "other",
      "outside",
    ]);
  });

  it("previews a drop, transfers membership, detaches and restores each move atomically", async () => {
    const { area, header, store } = await setup();
    const frame = {
      kind: "frame",
      id: "left",
      title: "Left",
      x: 400,
      y: 0,
      width: 600,
      height: 480,
    } as const;
    act(() =>
      store.edit([
        note,
        frame,
        { ...frame, id: "right", title: "Right", x: 1200 },
        { ...frame, id: "nested", title: "Inner", x: 500, width: 400, group: frame.id },
        { ...frame, id: "locked", title: "Locked", x: 500, width: 350, locked: true },
      ]),
    );
    const zoom = Number(area.querySelector("[data-zoom]")?.getAttribute("data-zoom"));
    const drag = (dx: number) => {
      fireEvent.pointerDown(header, { button: 0, clientX: 100, clientY: 100 });
      fireEvent.pointerMove(area, { clientX: 100 + dx * zoom, clientY: 100 });
    };
    const current = () => store.getSnapshot().document.items[0];
    drag(500);
    expect(area.querySelector("[data-frame-target=nested]")).toBeTruthy();
    expect(current()).toEqual(note);
    fireEvent.pointerCancel(area);
    expect(area.querySelector("[data-frame-target]")).toBeNull();
    expect(current()).toEqual(note);
    drag(500);
    fireEvent.pointerUp(area, { clientX: 100 + 500 * zoom, clientY: 100 });
    expect(current()).toMatchObject({ x: 500, group: "nested" });
    drag(800);
    expect(area.querySelector("[data-frame-target=right]")).toBeTruthy();
    fireEvent.pointerUp(area, { clientX: 100 + 800 * zoom, clientY: 100 });
    expect(current()).toMatchObject({ x: 1300, group: "right" });
    drag(500);
    expect(area.querySelector("[data-frame-target]")).toBeNull();
    fireEvent.pointerUp(area, { clientX: 100 + 500 * zoom, clientY: 100 });
    expect(current().group).toBeUndefined();
    expect(current().x).toBe(1800);
    fireEvent.keyDown(area, { key: "z", ctrlKey: true });
    expect(current()).toMatchObject({ x: 1300, group: "right" });
    fireEvent.keyDown(area, { key: "z", ctrlKey: true });
    expect(current()).toMatchObject({ x: 500, group: "nested" });
    fireEvent.keyDown(area, { key: "z", ctrlKey: true, shiftKey: true });
    expect(current()).toMatchObject({ x: 1300, group: "right" });
  });

  it("resizes all frame edges and corners without resizing or moving members", async () => {
    const { area, store } = await setup();
    const frame = {
      kind: "frame",
      id: "box",
      title: "Box",
      x: -40,
      y: -50,
      width: 600,
      height: 480,
    } as const;
    const member = { ...note, group: frame.id };
    act(() => store.edit([member, frame]));
    fireEvent.pointerDown(screen.getByRole("button", { name: "Select frame Box" }), { button: 0 });
    fireEvent.pointerUp(area);
    const zoom = Number(area.querySelector("[data-zoom]")?.getAttribute("data-zoom"));
    const handles = screen.getAllByRole("button", { name: /^Resize Box/ });
    expect(handles).toHaveLength(8);
    for (const handle of handles) {
      const edge = handle.dataset.resize || "";
      fireEvent.pointerDown(handle, { button: 0, clientX: 20, clientY: 20 });
      fireEvent.pointerMove(area, { clientX: 20 + 40 * zoom, clientY: 20 + 30 * zoom });
      fireEvent.pointerUp(area);
      expect(store.getSnapshot().document.items).toEqual([
        member,
        {
          ...frame,
          x: edge.includes("w") ? 0 : -40,
          y: edge.includes("n") ? -20 : -50,
          width: edge.includes("w") ? 560 : edge.includes("e") ? 640 : 600,
          height: edge.includes("n") ? 450 : edge.includes("s") ? 510 : 480,
        },
      ]);
      fireEvent.keyDown(area, { key: "z", ctrlKey: true });
    }
    fireEvent.keyDown(screen.getByRole("button", { name: "Resize Box left" }), {
      key: "ArrowRight",
      shiftKey: true,
    });
    expect(store.getSnapshot().document.items).toEqual([member, { ...frame, x: -30, width: 590 }]);
  });

  it("cancels a pointer gesture without saving partial movement", async () => {
    const { area, header, store } = await setup();
    fireEvent.pointerDown(header, { button: 0, clientX: 300, clientY: 250 });
    fireEvent.pointerMove(area, { clientX: 420, clientY: 280 });
    fireEvent.pointerCancel(area);
    expect(store.getSnapshot().document.items).toEqual([note]);
    expect(store.getSnapshot().dirty).toBe(false);
  });

  it("reads a note outside the zoomed world without changing the view or the board", async () => {
    localStorage.setItem("morph.canvas.view.session", '{"x":50,"y":20,"zoom":0.25}');
    const { area, store } = await setup();
    const world = area.querySelector<HTMLElement>("[data-canvas-world]");
    const before = world?.style.transform;
    expect(world?.dataset.zoom).toBe("0.25");
    const trigger = screen.getByRole("button", { name: "Preview Note" });
    fireEvent.click(trigger);
    const dialog = screen.getByRole("dialog", { name: "Note" });
    expect(area.contains(dialog)).toBe(false);
    expect(dialog.textContent).toContain("Creative direction");
    expect(dialog.querySelector("textarea")).toBeNull();
    const reader = dialog.querySelector("section") as HTMLElement;
    expect(document.activeElement).toBe(reader);
    fireEvent.wheel(reader, { deltaY: 100 });
    fireEvent.keyDown(reader, { key: "0" });
    fireEvent.keyDown(reader, { key: "Delete" });
    fireEvent.keyDown(reader, { key: "Escape" });
    act(() => vi.advanceTimersByTime(10));
    expect(screen.queryByRole("dialog")).toBeNull();
    expect(document.activeElement).toBe(trigger);
    expect(world?.style.transform).toBe(before);
    expect(store.getSnapshot().document.items).toEqual([note]);
    expect(store.getSnapshot().dirty).toBe(false);
  });

  it.each([false, true])(
    "uses the canvas sheet controls for notes (reduced motion: %s)",
    async (reduced) => {
      const { store } = await setup();
      vi.stubGlobal("matchMedia", (query: string) => ({
        matches: reduced && query === "(prefers-reduced-motion: reduce)",
      }));
      fireEvent.click(screen.getByRole("button", { name: "Preview Note" }));
      const dialog = screen.getByRole("dialog", { name: "Note" });
      expect(dialog.classList.contains("canvas-sheet")).toBe(true);
      expect(dialog.classList.contains("rounded-[22px]")).toBe(true);
      const animate = vi.fn(() => ({ cancel: vi.fn() }));
      Object.defineProperty(dialog, "animate", { value: animate });
      fireEvent.click(screen.getByRole("button", { name: "Expand" }));
      expect(dialog.dataset.expanded).toBe("true");
      expect(screen.getByRole("button", { name: "Collapse" }).getAttribute("aria-expanded")).toBe(
        "true",
      );
      fireEvent.keyDown(dialog, { key: "Escape" });
      expect(dialog.dataset.expanded).toBe("false");
      expect(animate).toHaveBeenCalledTimes(reduced ? 0 : 2);
      if (!reduced)
        expect(animate).toHaveBeenCalledWith(
          expect.any(Array),
          expect.objectContaining({ duration: 280 }),
        );
      fireEvent.keyDown(dialog, { key: "Escape" });
      expect(screen.queryByRole("dialog")).toBeNull();
      expect(store.getSnapshot().dirty).toBe(false);
    },
  );

  it("edits the source in the viewer and keeps the preview in sync", async () => {
    const { store } = await setup();
    fireEvent.click(screen.getByRole("button", { name: "Preview Note" }));
    fireEvent.click(screen.getByRole("button", { name: "Edit note" }));
    const editor = screen.getByRole("textbox", { name: "Edit canvas note" });
    expect(editor).toBe(document.activeElement);
    fireEvent.change(editor, { target: { value: "" } });
    expect(editor.isConnected).toBe(true);
    fireEvent.change(editor, { target: { value: "# Revised" } });
    expect(store.getSnapshot().document.items[0]).toEqual({ ...note, text: "# Revised" });
    fireEvent.keyDown(editor, { key: "Enter", ctrlKey: true });
    expect(screen.getByRole("heading", { name: "Revised" })).toBeTruthy();
    act(() => store.edit([{ ...note, text: "# Updated", locked: true }]));
    expect(screen.getByRole("heading", { name: "Updated" })).toBeTruthy();
    expect(screen.queryByRole("button", { name: "Edit note" })).toBeNull();
    act(() => store.edit([]));
    expect(screen.queryByRole("dialog")).toBeNull();
  });

  it.each(["locked", "shared"])("opens a %s note for reading only", async (mode) => {
    const item = { ...note, locked: mode === "locked" };
    vi.mocked(api.listCanvas).mockResolvedValueOnce({
      role: mode === "shared" ? "viewer" : "owner",
      nodes: [
        { id: "board", meta: { format: "morph.canvas", version: 1, items: [item] }, updated_at: 1 },
      ],
    });
    const { store } = await setup();
    fireEvent.click(screen.getByRole("button", { name: "Preview Note" }));
    expect(screen.getByRole("dialog").textContent).toContain("Creative direction");
    expect(screen.getByRole("button", { name: "Copy text" })).toBeTruthy();
    expect(screen.queryByRole("button", { name: "Edit note" })).toBeNull();
    fireEvent.click(screen.getByRole("button", { name: "Close note viewer" }));
    expect(screen.queryByRole("dialog")).toBeNull();
    expect(store.getSnapshot().dirty).toBe(false);
  });

  it("resizes with pointer and keyboard while keeping note typing local to the note", async () => {
    const { area, header, store } = await setup();
    fireEvent.keyDown(header, { key: "Enter" });
    const resize = screen.getByRole("button", { name: "Resize canvas item" });
    expect(resize.classList.contains("cursor-nwse-resize")).toBe(true);
    fireEvent.keyDown(resize, { key: "ArrowRight", shiftKey: true });
    expect(store.getSnapshot().document.items[0].width).toBe(290);
    fireEvent.doubleClick(header);
    const editor = screen.getByRole("textbox", { name: "Edit canvas note" });
    fireEvent.change(editor, { target: { value: "Keep this before navigating" } });
    fireEvent.keyDown(editor, { key: "Backspace" });
    fireEvent.keyDown(editor, { key: "ArrowRight" });
    expect(store.getSnapshot().document.items[0]).toEqual(
      expect.objectContaining({ text: "Keep this before navigating", x: 0 }),
    );
    fireEvent.keyDown(editor, { key: "Escape" });
    expect(area.querySelector("textarea")).toBeNull();
  });

  it("pans and zooms without changing the document or intercepting browser shortcuts outside it", async () => {
    const { area, store } = await setup();
    const world = area.querySelector<HTMLElement>("[data-canvas-world]");
    const before = world?.style.transform;
    fireEvent.pointerDown(area, { button: 1, clientX: 100, clientY: 100 });
    fireEvent.pointerMove(area, { clientX: 200, clientY: 180 });
    fireEvent.pointerUp(area);
    expect(world?.style.transform).not.toBe(before);
    const zoom = Number(world?.dataset.zoom);
    fireEvent.wheel(area, { ctrlKey: true, deltaY: -20, clientX: 400, clientY: 300 });
    expect(Number(world?.dataset.zoom)).toBeGreaterThan(zoom);
    expect(store.getSnapshot().dirty).toBe(false);
  });

  it("edits zoom around the viewport center without changing selection or document data", async () => {
    const { area, store, header } = await setup();
    fireEvent.keyDown(header, { key: "Enter" });
    const world = area.querySelector<HTMLElement>("[data-canvas-world]") as HTMLElement;
    const centerPoint = () => {
      const origin = /translate\(([-\d.]+)px, ([-\d.]+)px\)/.exec(world.style.transform);
      if (!origin) throw new Error("Missing viewport transform");
      const zoom = Number(world.dataset.zoom);
      return { x: (450 - Number(origin[1])) / zoom, y: (350 - Number(origin[2])) / zoom };
    };
    const before = centerPoint();
    const input = screen.getByRole("textbox", { name: "Canvas zoom percentage" });
    act(() => input.focus());
    fireEvent.change(input, { target: { value: "125" } });
    fireEvent.keyDown(input, { key: "Enter" });
    expect(world.dataset.zoom).toBe("1.25");
    expect(centerPoint().x).toBeCloseTo(before.x);
    expect(centerPoint().y).toBeCloseTo(before.y);
    act(() => input.focus());
    fireEvent.change(input, { target: { value: "250" } });
    fireEvent.keyDown(input, { key: "Escape" });
    expect(world.dataset.zoom).toBe("1.25");
    expect(header.getAttribute("aria-pressed")).toBe("true");
    expect(store.getSnapshot().document.items).toEqual([note]);
    expect(store.getSnapshot().dirty).toBe(false);
  });

  it("deletes only canvas items and restores them with redo and undo", async () => {
    const { area, store } = await setup();
    fireEvent.keyDown(area, { key: "a", metaKey: true });
    fireEvent.keyDown(area, { key: "Delete" });
    expect(store.getSnapshot().document.items).toEqual([]);
    fireEvent.keyDown(area, { key: "z", metaKey: true });
    expect(store.getSnapshot().document.items).toEqual([note]);
    fireEvent.keyDown(area, { key: "z", metaKey: true, shiftKey: true });
    expect(store.getSnapshot().document.items).toEqual([]);
  });

  it.each(["press", "release"])(
    "waits for release before opening a right-click menu (contextmenu on %s)",
    async (when) => {
      const { area, header, store } = await setup();
      const world = area.querySelector<HTMLElement>("[data-canvas-world]");
      const before = world?.style.transform;
      const down = { button: 2, clientX: 350, clientY: 280 };
      const up = { button: 2, clientX: 352, clientY: 281 };
      fireEvent.pointerDown(header, down);
      if (when === "press") expect(fireEvent.contextMenu(header, down)).toBe(false);
      fireEvent.pointerMove(area, { ...up, buttons: 2 });
      expect(screen.queryByRole("menu")).toBeNull();
      expect(header.getAttribute("aria-pressed")).toBe("false");
      fireEvent.pointerUp(area, up);
      if (when === "release") expect(fireEvent.contextMenu(area, up)).toBe(false);
      expect(screen.getByRole("menuitem", { name: "Duplicate" })).toBeTruthy();
      expect(header.getAttribute("aria-pressed")).toBe("true");
      expect(world?.style.transform).toBe(before);
      expect(store.getSnapshot().dirty).toBe(false);
    },
  );

  it.each(["press", "release"])(
    "right-drags the view over cards without selecting or showing a menu (contextmenu on %s)",
    async (when) => {
      localStorage.setItem("morph.canvas.view.session", '{"x":20,"y":30,"zoom":0.5}');
      const { area, header, store } = await setup();
      const world = area.querySelector<HTMLElement>("[data-canvas-world]");
      const down = { button: 2, clientX: 300, clientY: 250 };
      const up = { button: 2, clientX: 360, clientY: 220 };
      fireEvent.pointerDown(
        when === "press" ? header : screen.getByRole("button", { name: "Preview Note" }),
        down,
      );
      if (when === "press") fireEvent.contextMenu(header, down);
      fireEvent.pointerMove(area, { buttons: 2, clientX: 350, clientY: 230 });
      expect(area.classList.contains("cursor-grabbing")).toBe(true);
      expect(world?.style.transform).toBe("translate(70px, 10px) scale(0.5)");
      fireEvent.pointerUp(area, up);
      if (when === "release") expect(fireEvent.contextMenu(area, up)).toBe(false);
      expect(area.classList.contains("cursor-grabbing")).toBe(false);
      expect(world?.style.transform).toBe("translate(80px, 0px) scale(0.5)");
      expect(screen.queryByRole("menu")).toBeNull();
      expect(header.getAttribute("aria-pressed")).toBe("false");
      expect(screen.getByRole("button", { name: "Select tool", pressed: true })).toBeTruthy();
      expect(store.getSnapshot().document.items).toEqual([note]);
      expect(store.getSnapshot().canUndo).toBe(false);
      expect(store.getSnapshot().dirty).toBe(false);
    },
  );

  it("preserves selection on fast right drags and cancels without a stray menu", async () => {
    const { area, header, store } = await setup();
    fireEvent.keyDown(header, { key: "Enter" });
    const world = area.querySelector<HTMLElement>("[data-canvas-world]");
    const before = world?.style.transform;
    const origin = { button: 2, clientX: 100, clientY: 120 };
    const end = { button: 2, clientX: 150, clientY: 140 };
    fireEvent.pointerDown(area, origin);
    fireEvent.pointerMove(area, end);
    fireEvent.pointerCancel(area);
    fireEvent.contextMenu(area, end);
    expect(world?.style.transform).toBe(before);
    expect(screen.queryByRole("menu")).toBeNull();
    fireEvent.pointerDown(area, origin);
    fireEvent.pointerMove(area, { ...origin, clientX: origin.clientX + 4 });
    fireEvent.pointerUp(area, origin);
    fireEvent.contextMenu(area, origin);
    expect(world?.style.transform).toBe(before);
    expect(screen.queryByRole("menu")).toBeNull();
    fireEvent.pointerDown(area, origin);
    fireEvent.pointerUp(area, end);
    fireEvent.contextMenu(area, end);
    expect(world?.style.transform).not.toBe(before);
    expect(header.getAttribute("aria-pressed")).toBe("true");
    expect(screen.queryByRole("menu")).toBeNull();
    expect(store.getSnapshot().dirty).toBe(false);
    fireEvent.pointerDown(area, origin);
    fireEvent.pointerUp(area, origin);
    expect(screen.getByRole("menu", { name: "Canvas context menu" })).toBeTruthy();
  });

  it("keeps Command-left drag as a normal card move", async () => {
    const { area, header, store } = await setup();
    const world = area.querySelector<HTMLElement>("[data-canvas-world]");
    const before = world?.style.transform;
    fireEvent.pointerDown(header, { button: 0, metaKey: true, clientX: 100, clientY: 100 });
    fireEvent.pointerUp(area, { button: 0, metaKey: true, clientX: 130, clientY: 120 });
    expect(world?.style.transform).toBe(before);
    expect(store.getSnapshot().document.items[0]).toMatchObject({ x: 30, y: 20 });
  });

  it("opens card commands on right click and duplicates nearby without changing the original", async () => {
    const { header, store, area } = await setup();
    fireEvent.contextMenu(header, { clientX: 350, clientY: 280 });
    expect(screen.getByRole("menu", { name: "Canvas context menu" })).toBeTruthy();
    expect(header.getAttribute("aria-pressed")).toBe("true");
    fireEvent.click(screen.getByRole("menuitem", { name: "Duplicate" }));
    expect(screen.queryByRole("menu")).toBeNull();
    const items = store.getSnapshot().document.items;
    expect(items).toHaveLength(2);
    expect(items[0]).toEqual(note);
    expect(items[1]).toEqual(expect.objectContaining({ x: 32, y: 32, text: note.text }));
    expect(items[1].id).not.toBe(note.id);
    fireEvent.keyDown(area, { key: "z", ctrlKey: true });
    expect(store.getSnapshot().document.items).toEqual([note]);
  });

  it("creates a note at the clicked world position and focuses its editor", async () => {
    const { area, store } = await setup();
    const world = area.querySelector<HTMLElement>("[data-canvas-world]") as HTMLElement;
    const origin = /translate\(([-\d.]+)px, ([-\d.]+)px\)/.exec(
      world.style.transform,
    ) as RegExpExecArray;
    const zoom = Number(world.dataset.zoom);
    fireEvent.contextMenu(area, { clientX: 650, clientY: 420 });
    fireEvent.click(screen.getByRole("menuitem", { name: "New note" }));
    const added = store.getSnapshot().document.items[1];
    expect(added.x * zoom + Number(origin[1])).toBeCloseTo(650);
    expect(added.y * zoom + Number(origin[2])).toBeCloseTo(420);
    expect(screen.getByRole("textbox", { name: "Edit canvas note" })).toBe(document.activeElement);
  });

  it("supports keyboard menu navigation and closes Escape without clearing selection", async () => {
    const { header, area } = await setup();
    fireEvent.pointerDown(header, { button: 0 });
    fireEvent.pointerUp(area);
    fireEvent.keyDown(area, { key: "F10", shiftKey: true });
    const menu = screen.getByRole("menu", { name: "Canvas context menu" });
    act(() => vi.advanceTimersByTime(0));
    expect(document.activeElement).toBe(screen.getByRole("menuitem", { name: "Copy" }));
    fireEvent.keyDown(menu, { key: "ArrowDown" });
    expect(document.activeElement).toBe(
      screen.getByRole("menuitem", { name: "Copy with upstream workflow" }),
    );
    fireEvent.keyDown(menu, { key: "Escape" });
    act(() => vi.advanceTimersByTime(0));
    expect(screen.queryByRole("menu")).toBeNull();
    expect(header.getAttribute("aria-pressed")).toBe("true");
    expect(document.activeElement).toBe(area);
  });

  it("preserves the browser menu for Shift-right-click and text editing", async () => {
    const { header, area } = await setup();
    fireEvent.pointerDown(header, { button: 2, shiftKey: true });
    fireEvent.pointerUp(header, { button: 2, shiftKey: true });
    expect(area.setPointerCapture).not.toHaveBeenCalled();
    const shifted = new MouseEvent("contextmenu", {
      bubbles: true,
      cancelable: true,
      shiftKey: true,
    });
    header.dispatchEvent(shifted);
    expect(shifted.defaultPrevented).toBe(false);
    expect(screen.queryByRole("menu")).toBeNull();
    fireEvent.doubleClick(header);
    const editing = new MouseEvent("contextmenu", { bubbles: true, cancelable: true });
    const editor = screen.getByRole("textbox", { name: "Edit canvas note" });
    fireEvent.pointerDown(editor, { button: 2 });
    fireEvent.pointerUp(editor, { button: 2 });
    expect(area.setPointerCapture).not.toHaveBeenCalled();
    editor.dispatchEvent(editing);
    expect(editing.defaultPrevented).toBe(false);
    expect(screen.queryByRole("menu")).toBeNull();
  });

  it("never offers enabled mutation commands to a shared viewer", async () => {
    vi.mocked(api.listCanvas).mockResolvedValueOnce({
      role: "viewer",
      nodes: [
        { id: "board", meta: { format: "morph.canvas", version: 1, items: [note] }, updated_at: 1 },
      ],
    });
    const { header, store } = await setup();
    fireEvent.contextMenu(header, { clientX: 350, clientY: 280 });
    for (const name of ["Duplicate", "Lock", "Remove from canvas"])
      expect(screen.getByRole("menuitem", { name })).toHaveProperty("disabled", true);
    fireEvent.click(screen.getByRole("menuitem", { name: "Remove from canvas" }));
    expect(store.getSnapshot().document.items).toEqual([note]);
    expect(screen.getByRole("menuitem", { name: "Fit selection" })).toHaveProperty(
      "disabled",
      false,
    );
  });
});

it("pans and zooms a 2,000-output board without rendering its card contents again", async () => {
  const items: CanvasItem[] = [];
  for (let n = 0; n < 285; n++) {
    const id = `card-${n}`;
    const outputs = Array.from({ length: n < 245 ? 8 : 1 }, (_, k) => `${id}-${k}`);
    items.push({
      ...note,
      id,
      x: n * 300,
      kind: "generation",
      prompt: id,
      modality: "image",
      output_ids: outputs,
      versions: outputs.map((file_id) => ({ file_id, id: file_id, prompt: id, created_at: 1 })),
    });
    for (const output of outputs) {
      items.push({
        ...note,
        id: output,
        kind: "file",
        file: {
          root: "output",
          path: output,
          name: output,
          type: "file",
          mime: "image/png",
          size_bytes: 1,
          modified_at: 1,
        },
      });
    }
  }
  const store = new CanvasStore("session");
  vi.spyOn(store, "getSnapshot").mockReturnValue({
    ...store.getSnapshot(),
    ready: true,
    document: { format: "morph.canvas", version: 1, items },
  });
  drawGeneration.mockClear();
  const view = render(<TestCanvas store={store} />);
  const area = view.container.querySelector("[role=application]") as HTMLElement;
  const world = view.container.querySelector("[data-canvas-world]") as HTMLElement;
  expect(items).toHaveLength(2285);
  expect(view.container.querySelectorAll("[data-canvas-item]")).toHaveLength(285);
  expect(drawGeneration).toHaveBeenCalledTimes(285);
  const before = world.style.transform;
  fireEvent.wheel(area, { deltaX: 20, deltaY: 25 });
  expect(world.style.transform).not.toBe(before);
  fireEvent.wheel(area, { ctrlKey: true, deltaY: 14 });
  expect(world.dataset.zoom).not.toBe("1");
  expect(drawGeneration).toHaveBeenCalledTimes(285);
});

it("hides recent image cards on pan, caps offscreen cards and never preloads the entire board", async () => {
  vi.stubGlobal(
    "ResizeObserver",
    class {
      observe() {}
      disconnect() {}
    },
  );
  localStorage.setItem("morph.canvas.view.session", JSON.stringify({ x: 0, y: 0, zoom: 1 }));
  const items: CanvasItem[] = Array.from({ length: 68 }, (_, i) => ({
    ...note,
    id: `image-${i}`,
    kind: "file",
    x: i < 65 ? 0 : 2000 * (i - 64),
    file: {
      root: "output",
      path: `${i}.png`,
      name: `${i}.png`,
      type: "file",
      mime: "image/png",
      size_bytes: 3,
      modified_at: 1,
    },
  }));
  const store = new CanvasStore("session");
  vi.spyOn(store, "getSnapshot").mockReturnValue({
    ...store.getSnapshot(),
    ready: true,
    document: { format: "morph.canvas", version: 1, items: [note, ...items] },
  });
  const context = {
    imageCache: new ThumbnailCache(),
    visible: true,
    open: vi.fn(),
    close: vi.fn(),
    addFile: vi.fn(),
  };
  const view = render(
    <CanvasContext value={context}>
      <TestCanvas store={store} />
    </CanvasContext>,
  );
  const area = view.container.querySelector("[role=application]") as HTMLElement;
  const cards = () => area.querySelectorAll("[data-canvas-item]");
  const card = (id: string) => area.querySelector<HTMLElement>(`[data-canvas-item="${id}"]`);
  const first = card("image-0");
  expect(first).toBeTruthy();
  expect(cards()).toHaveLength(66);
  expect(card("image-65")).toBeNull();
  fireEvent.wheel(area, { deltaX: 2000 });
  expect(card("brief")).toBeNull();
  expect(cards()).toHaveLength(65);
  expect(card("image-0")).toBe(first);
  expect(first?.parentElement?.style.display).toBe("none");
  const recent = card("image-65");
  expect(recent).toBeTruthy();
  fireEvent.wheel(area, { deltaX: 2000 });
  expect(cards()).toHaveLength(65);
  expect(recent?.parentElement?.style.display).toBe("none");
  fireEvent.wheel(area, { deltaX: -2000 });
  expect(card("image-65")).toBe(recent);
  expect(recent?.parentElement?.style.display).toBe("contents");
  expect(card("image-67")).toBeNull();
  view.rerender(
    <CanvasContext value={{ ...context, shared: true, imageCache: undefined }}>
      <TestCanvas store={store} />
    </CanvasContext>,
  );
  expect(cards()).toHaveLength(1);
  expect(card("image-0")).toBeNull();
});
