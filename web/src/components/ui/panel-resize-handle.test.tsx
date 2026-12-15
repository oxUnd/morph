import { act, fireEvent, render, screen } from "@testing-library/react";
import { type CSSProperties, useRef } from "react";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { type PanelName, usePanelWidth } from "@/hooks/use-panel-width";
import { PanelResizeHandle } from "./panel-resize-handle";

function Panel({ name = "sessions" }: { name?: PanelName }) {
  const container = useRef<HTMLDivElement>(null);
  const panel = usePanelWidth(name, container);
  return (
    <div ref={container} data-testid="panel" style={{ width: panel.width } as CSSProperties}>
      <PanelResizeHandle
        label={`Resize ${name}`}
        controls="content"
        edge={name === "files" ? "left" : "right"}
        width={panel.width}
        min={panel.min}
        max={panel.max}
        onChange={panel.change}
        onCommit={panel.commit}
        onCancel={panel.cancel}
        onReset={panel.reset}
      />
      <video id="content" aria-label="Preview" controls>
        <track kind="captions" />
      </video>
    </div>
  );
}

let available = 1440;
let resize: () => void;
beforeEach(() => {
  available = 1440;
  localStorage.clear();
  vi.spyOn(HTMLElement.prototype, "getBoundingClientRect").mockImplementation(
    () => ({ width: available }) as DOMRect,
  );
  vi.stubGlobal(
    "ResizeObserver",
    class {
      constructor(callback: () => void) {
        resize = callback;
      }
      observe() {}
      disconnect() {}
    },
  );
  vi.stubGlobal(
    "PointerEvent",
    class extends MouseEvent {
      pointerId: number;
      isPrimary: boolean;
      constructor(type: string, init: PointerEventInit = {}) {
        super(type, init);
        this.pointerId = init.pointerId ?? 1;
        this.isPrimary = init.isPrimary ?? true;
      }
    },
  );
  Object.defineProperties(HTMLElement.prototype, {
    setPointerCapture: { configurable: true, value: vi.fn() },
    hasPointerCapture: { configurable: true, value: () => true },
    releasePointerCapture: { configurable: true, value: vi.fn() },
  });
});
afterEach(() => {
  vi.restoreAllMocks();
  vi.unstubAllGlobals();
});

describe("resizable workspace panels", () => {
  it.each(["sessions", "files", "chat"] as const)(
    "drags %s from the correct edge, saves on release and retains the preview element",
    (name) => {
      render(<Panel name={name} />);
      const separator = screen.getByRole("separator");
      const preview = screen.getByLabelText("Preview") as HTMLVideoElement;
      preview.currentTime = 12;
      const initial = Number(separator.getAttribute("aria-valuenow"));
      fireEvent.pointerDown(separator, { clientX: 500 });
      fireEvent.pointerMove(separator, { clientX: name === "files" ? 400 : 600 });
      expect(separator.getAttribute("aria-valuenow")).toBe(String(initial + 100));
      expect(localStorage.getItem(`morph.panel-width.${name}`)).toBeNull();
      fireEvent.pointerUp(separator, { clientX: name === "files" ? 400 : 600 });
      expect(localStorage.getItem(`morph.panel-width.${name}`)).toBe(String(initial + 100));
      expect(screen.getByLabelText("Preview")).toBe(preview);
      expect(preview.currentTime).toBe(12);
      expect(document.body.style.userSelect).toBe("");
    },
  );

  it.each(["sessions", "files", "chat"] as const)(
    "uses the final %s release position with no fixed or proportional cap",
    (name) => {
      available = 3200;
      render(<Panel name={name} />);
      const handle = screen.getByRole("separator");
      const initial = Number(handle.getAttribute("aria-valuenow"));
      const direction = name === "files" ? -1 : 1;
      const start = name === "files" ? 2700 : 300;
      fireEvent.pointerDown(handle, { clientX: start });
      fireEvent.pointerUp(document.body, { clientX: start + direction * (2300 - initial) });
      expect(handle.getAttribute("aria-valuenow")).toBe("2300");
      fireEvent.pointerDown(handle, { clientX: 500 });
      fireEvent.pointerMove(handle, { clientX: 500 - direction * 10 });
      fireEvent.pointerUp(handle, { clientX: 500 - direction * 90 });
      expect(localStorage.getItem(`morph.panel-width.${name}`)).toBe("2210");
      fireEvent.keyDown(handle, { key: "End" });
      expect(handle.getAttribute("aria-valuenow")).toBe(
        String(3200 - (name === "chat" ? 420 : 340)),
      );
    },
  );

  it("supports keyboard adjustments, limits and reset", () => {
    render(<Panel />);
    const separator = screen.getByRole("separator");
    fireEvent.keyDown(separator, { key: "ArrowRight" });
    expect(separator.getAttribute("aria-valuenow")).toBe("236");
    fireEvent.keyDown(separator, { key: "ArrowLeft", shiftKey: true });
    expect(separator.getAttribute("aria-valuenow")).toBe("200");
    fireEvent.keyDown(separator, { key: "End" });
    expect(separator.getAttribute("aria-valuenow")).toBe("1100");
    fireEvent.doubleClick(separator);
    expect(separator.getAttribute("aria-valuenow")).toBe("220");
    expect(localStorage.getItem("morph.panel-width.sessions")).toBeNull();
    fireEvent.keyDown(separator, { key: "Home" });
    fireEvent.keyDown(separator, { key: "Enter" });
    expect(separator.getAttribute("aria-valuenow")).toBe("220");
  });

  it("reserves canvas space while retaining the saved chat width and resets to the available split", () => {
    localStorage.setItem("morph.panel-width.chat", "800");
    render(<Panel name="chat" />);
    const separator = screen.getByRole("separator");
    expect(separator.getAttribute("aria-valuenow")).toBe("800");
    act(() => {
      available = 900;
      resize();
    });
    expect(separator.getAttribute("aria-valuenow")).toBe("480");
    expect(localStorage.getItem("morph.panel-width.chat")).toBe("800");
    act(() => {
      available = 1440;
      resize();
    });
    expect(separator.getAttribute("aria-valuenow")).toBe("800");
    fireEvent.doubleClick(separator);
    expect(separator.getAttribute("aria-valuenow")).toBe("576");
    expect(localStorage.getItem("morph.panel-width.chat")).toBeNull();
    act(() => {
      available = 900;
      resize();
    });
    expect(separator.getAttribute("aria-valuenow")).toBe("360");
  });

  it("commits when the release reaches the drag shield instead of the handle", () => {
    const view = render(<Panel />);
    const separator = screen.getByRole("separator");
    fireEvent.pointerDown(separator, { clientX: 220 });
    fireEvent.pointerMove(separator, { clientX: 320 });
    fireEvent.pointerUp(document.body, { clientX: 320 });
    expect(localStorage.getItem("morph.panel-width.sessions")).toBe("320");
    expect(document.body.style.cursor).toBe("");
    view.unmount();
    render(<Panel />);
    expect(screen.getByRole("separator").getAttribute("aria-valuenow")).toBe("320");
  });

  it.each(["escape", "cancel", "lost", "blur"])(
    "cancels %s and restores the previous width and selection",
    (reason) => {
      document.body.style.userSelect = "text";
      document.body.style.cursor = "auto";
      const view = render(<Panel />);
      const separator = screen.getByRole("separator");
      fireEvent.pointerDown(separator, { clientX: 220 });
      fireEvent.pointerMove(separator, { clientX: 320 });
      expect(separator.getAttribute("aria-valuenow")).toBe("320");
      if (reason === "escape") fireEvent.keyDown(window, { key: "Escape" });
      else if (reason === "cancel") fireEvent.pointerCancel(separator);
      else if (reason === "lost") fireEvent.lostPointerCapture(separator);
      else fireEvent.blur(window);
      expect(separator.getAttribute("aria-valuenow")).toBe("220");
      expect(localStorage.getItem("morph.panel-width.sessions")).toBeNull();
      expect(document.body.style.userSelect).toBe("text");
      expect(document.body.style.cursor).toBe("auto");
      view.unmount();
      document.body.style.userSelect = "";
      document.body.style.cursor = "";
    },
  );

  it("remembers each panel independently and clamps smaller layouts without overwriting the saved preference", () => {
    localStorage.setItem("morph.panel-width.sessions", "400");
    localStorage.setItem("morph.panel-width.files", "850");
    const view = render(<Panel name="files" />);
    const separator = screen.getByRole("separator");
    expect(separator.getAttribute("aria-valuenow")).toBe("850");
    act(() => {
      available = 900;
      resize();
    });
    expect(separator.getAttribute("aria-valuenow")).toBe("560");
    expect(localStorage.getItem("morph.panel-width.files")).toBe("850");
    fireEvent.pointerDown(separator, { clientX: 500 });
    fireEvent.pointerMove(separator, { clientX: 600 });
    expect(separator.getAttribute("aria-valuenow")).toBe("460");
    fireEvent.keyDown(window, { key: "Escape" });
    expect(separator.getAttribute("aria-valuenow")).toBe("560");
    act(() => {
      available = 1440;
      resize();
    });
    expect(separator.getAttribute("aria-valuenow")).toBe("850");
    view.unmount();
    render(<Panel />);
    expect(screen.getByRole("separator").getAttribute("aria-valuenow")).toBe("400");
  });

  it("keeps resizing usable when saved preferences are invalid or storage is blocked", () => {
    localStorage.setItem("morph.panel-width.sessions", "not a width");
    render(<Panel />);
    const separator = screen.getByRole("separator");
    expect(separator.getAttribute("aria-valuenow")).toBe("220");
    vi.spyOn(Storage.prototype, "setItem").mockImplementation(() => {
      throw new Error("Blocked");
    });
    fireEvent.keyDown(separator, { key: "ArrowRight" });
    expect(separator.getAttribute("aria-valuenow")).toBe("236");
  });

  it("restores document interaction when a drag is unmounted", () => {
    const view = render(<Panel />);
    fireEvent.pointerDown(screen.getByRole("separator"), { clientX: 220 });
    expect(document.body.style.cursor).toBe("col-resize");
    view.unmount();
    expect(document.body.style.cursor).toBe("");
    expect(document.body.style.userSelect).toBe("");
  });
});
