import { act, fireEvent, render, screen, within } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { afterEach, beforeEach, expect, it, vi } from "vitest";
import { ImagePreview } from "./image-preview";

let resize: (width: number, height: number) => void;
beforeEach(() => {
  vi.stubGlobal(
    "ResizeObserver",
    class {
      constructor(callback: ResizeObserverCallback) {
        resize = (width, height) =>
          callback(
            [{ contentRect: { width, height } } as ResizeObserverEntry],
            this as unknown as ResizeObserver,
          );
      }
      observe() {
        resize(432, 332);
      }
      disconnect() {}
    },
  );
  vi.stubGlobal(
    "PointerEvent",
    class extends MouseEvent {
      pointerId: number;
      constructor(type: string, options: PointerEventInit = {}) {
        super(type, options);
        this.pointerId = options.pointerId ?? 0;
      }
    },
  );
  Object.defineProperty(Element.prototype, "setPointerCapture", {
    configurable: true,
    value: vi.fn(),
  });
  Object.defineProperty(HTMLDialogElement.prototype, "showModal", {
    configurable: true,
    value: function (this: HTMLDialogElement) {
      this.open = true;
      this.querySelector<HTMLButtonElement>("button")?.focus();
    },
  });
  Object.defineProperty(HTMLDialogElement.prototype, "close", {
    configurable: true,
    value: function (this: HTMLDialogElement) {
      this.open = false;
    },
  });
});
afterEach(() => {
  vi.restoreAllMocks();
  vi.unstubAllGlobals();
});

function load(image: HTMLElement) {
  Object.defineProperties(image, {
    naturalWidth: { configurable: true, value: 1200 },
    naturalHeight: { configurable: true, value: 900 },
  });
  fireEvent.load(image);
}
function open() {
  const onInfo = vi.fn();
  const onError = vi.fn();
  render(<ImagePreview name="photo.jpg" url="/photo.jpg" onError={onError} onInfo={onInfo} />);
  const image = screen.getByRole("img", { name: "photo.jpg" });
  load(image);
  return { image, viewport: screen.getByRole("application"), onInfo, onError };
}

it("fits actual image pixels, zooms, pans within the image, and resets without changing bytes", () => {
  const { image, viewport, onInfo } = open();
  expect(image.style.width).toBe("400px");
  expect(onInfo).toHaveBeenCalledWith({ width: 1200, height: 900 });
  fireEvent.click(screen.getByRole("button", { name: "Actual size (100%)" }));
  expect(image.style.width).toBe("1200px");
  expect(screen.getByText("100%")).toBeTruthy();
  fireEvent.keyDown(viewport, { key: "ArrowRight" });
  expect(image.style.transform).toContain("-40px");
  for (let index = 0; index < 40; index++) fireEvent.keyDown(viewport, { key: "ArrowRight" });
  expect(image.style.transform).toContain("-400px");
  fireEvent.click(screen.getByRole("button", { name: "Zoom in" }));
  expect(image.style.width).toBe("1500px");
  fireEvent.keyDown(viewport, { key: "0" });
  expect(image.style.width).toBe("400px");
  expect(image.style.transform).toBe("translate(calc(-50% + 0px), calc(-50% + 0px))");
  expect(image.getAttribute("src")).toBe("/photo.jpg");
});

it("keeps fit responsive to pane resizing and supports wheel and pointer pan", () => {
  const { image, viewport } = open();
  act(() => resize(232, 332));
  expect(image.style.width).toBe("200px");
  fireEvent.keyDown(viewport, { key: "1" });
  fireEvent.pointerDown(viewport, { button: 0, clientX: 100, clientY: 100 });
  fireEvent.pointerMove(viewport, { clientX: 130, clientY: 120 });
  fireEvent.pointerUp(viewport);
  expect(image.style.transform).toContain("30px");
  expect(image.style.transform).toContain("20px");
  fireEvent.wheel(viewport, { deltaY: 40 });
  expect(image.style.transform).toContain("-20px");
  fireEvent.wheel(viewport, { ctrlKey: true, deltaY: -100, clientX: 0, clientY: 0 });
  expect(Number.parseFloat(image.style.width)).toBeGreaterThan(1200);
  fireEvent.click(screen.getByRole("button", { name: "Fit image" }));
  expect(image.style.width).toBe("200px");
});

it("opens a modal focused view, supports keyboard controls and restores trigger focus on Escape", async () => {
  open();
  const user = userEvent.setup();
  const trigger = screen.getByRole("button", { name: "Open focused image view" });
  await user.click(trigger);
  const modal = screen.getByRole("dialog", { name: "photo.jpg" });
  expect((modal as HTMLDialogElement).open).toBe(true);
  expect(document.activeElement).toBe(
    within(modal).getByRole("button", { name: "Close focused view" }),
  );
  const image = within(modal).getByRole("img");
  load(image);
  fireEvent.keyDown(within(modal).getByRole("application"), { key: "1" });
  expect(image.style.width).toBe("1200px");
  within(modal).getByRole("button", { name: "Close focused view" }).focus();
  await user.keyboard("{Shift>}{Tab}{/Shift}");
  expect(document.activeElement).toBe(within(modal).getByRole("button", { name: "Fit image" }));
  await user.tab();
  expect(document.activeElement).toBe(
    within(modal).getByRole("button", { name: "Close focused view" }),
  );
  fireEvent(modal, new Event("cancel", { cancelable: true }));
  expect(screen.queryByRole("dialog")).toBeNull();
  expect(document.activeElement).toBe(trigger);
  expect(screen.getAllByRole("img")).toHaveLength(1);
});

it("shows loading and reports a decode failure without presenting usable zoom controls", () => {
  const onError = vi.fn();
  render(<ImagePreview name="broken.png" url="/broken.png" onError={onError} />);
  expect(screen.getByRole("status", { name: "Loading image" })).toBeTruthy();
  expect((screen.getByRole("button", { name: "Zoom in" }) as HTMLButtonElement).disabled).toBe(
    true,
  );
  fireEvent.error(screen.getByRole("img"));
  expect(onError).toHaveBeenCalledOnce();
});

it("pinches with two pointers and stops a cancelled touch gesture", () => {
  const { image, viewport } = open();
  fireEvent.pointerDown(viewport, { pointerId: 1, button: 0, clientX: 100, clientY: 100 });
  fireEvent.pointerDown(viewport, { pointerId: 2, button: 0, clientX: 200, clientY: 100 });
  fireEvent.pointerMove(viewport, { pointerId: 2, clientX: 300, clientY: 100 });
  expect(Number.parseFloat(image.style.width)).toBeCloseTo(800);
  fireEvent.pointerCancel(viewport, { pointerId: 2 });
  const position = image.style.transform;
  fireEvent.pointerMove(viewport, { pointerId: 2, clientX: 400, clientY: 100 });
  expect(image.style.transform).toBe(position);
});
