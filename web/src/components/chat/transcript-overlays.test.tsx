import { act, fireEvent, render, screen } from "@testing-library/react";
import { afterEach, expect, it, vi } from "vitest";
import { TranscriptOverlays } from "./transcript-overlays";

afterEach(() => {
  vi.restoreAllMocks();
  vi.unstubAllGlobals();
});

function layout() {
  const size = { width: 1000, panelWidth: 384, panelHeight: 240 };
  let resized = () => {};
  vi.stubGlobal(
    "ResizeObserver",
    class {
      constructor(callback: () => void) {
        resized = callback;
      }
      observe() {}
      disconnect() {}
    },
  );
  vi.spyOn(HTMLElement.prototype, "getBoundingClientRect").mockImplementation(function (
    this: HTMLElement,
  ) {
    if (this instanceof HTMLButtonElement) return new DOMRect(0, 0, 140, 32);
    if (this.tagName === "ASIDE")
      return new DOMRect(size.width - size.panelWidth, 0, size.panelWidth, size.panelHeight);
    if (this.classList.contains("max-w-sm"))
      return new DOMRect(size.width - 384, 0, 384, size.panelHeight);
    return new DOMRect(0, 0, size.width, 0);
  });
  return { size, resize: () => act(() => resized()) };
}

it("keeps the jump button at the bottom when a wide panel expands or updates", () => {
  const { size, resize } = layout();
  render(<TranscriptOverlays showLatest onLatest={vi.fn()} dock={<aside>Plan</aside>} />);
  const button = screen.getByRole("button", { name: "Latest messages" });
  expect(button.style.left).toBe("500px");
  expect(button.style.bottom).toBe("12px");
  size.panelHeight = 420;
  resize();
  expect(screen.getByRole("button", { name: "Latest messages" })).toBe(button);
  expect(button.style.left).toBe("500px");
  expect(button.style.bottom).toBe("12px");
});

it("uses available horizontal space before stacking and returns beside a collapsed panel", () => {
  const { size, resize } = layout();
  size.width = 700;
  render(<TranscriptOverlays showLatest onLatest={vi.fn()} dock={<aside>Plan</aside>} />);
  const button = screen.getByRole("button", { name: "Latest messages" });
  expect(button.style.left).toBe("234px");
  expect(button.style.bottom).toBe("12px");
  size.width = 350;
  size.panelWidth = 350;
  resize();
  expect(button.style.left).toBe("175px");
  expect(button.style.bottom).toBe("252px");
  size.panelWidth = 124;
  size.panelHeight = 36;
  resize();
  expect(button.style.left).toBe("144px");
  expect(button.style.bottom).toBe("12px");
});

it("resumes conversation following and hides without leaving an empty overlay", () => {
  layout();
  const latest = vi.fn();
  const view = render(<TranscriptOverlays showLatest onLatest={latest} />);
  const button = screen.getByRole("button", { name: "Latest messages" });
  expect(button.style.left).toBe("500px");
  fireEvent.click(button);
  expect(latest).toHaveBeenCalledOnce();
  view.rerender(<TranscriptOverlays showLatest={false} onLatest={latest} />);
  expect(view.container.childElementCount).toBe(0);
});
