import { act, fireEvent, render, screen } from "@testing-library/react";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { useTranscriptScroll } from "./use-transcript-scroll";

function Conversation({ text = "Thinking" }: { text?: string }) {
  const scroll = useTranscriptScroll();
  return (
    <>
      <div ref={scroll.viewportRef} onScroll={scroll.onScroll} data-testid="viewport">
        <div ref={scroll.contentRef}>{text}</div>
      </div>
      <button type="button" onClick={scroll.pause}>
        Inspect reasoning
      </button>
      {scroll.showLatest && (
        <button type="button" onClick={scroll.jumpToLatest}>
          Latest messages
        </button>
      )}
      <output>{scroll.following ? "Following" : "Paused"}</output>
    </>
  );
}

describe("conversation scrolling", () => {
  let notifyResize: () => void;
  let frame: FrameRequestCallback | null;
  let writes: number[];
  let height: number;
  let top: number;

  function flushFrame() {
    act(() => {
      const pending = frame;
      frame = null;
      pending?.(0);
    });
  }

  function resize() {
    act(() => notifyResize());
    flushFrame();
  }

  function measure() {
    const viewport = screen.getByTestId("viewport");
    Object.defineProperties(viewport, {
      clientHeight: { get: () => 400 },
      scrollHeight: { get: () => height },
      scrollTop: {
        get: () => top,
        set: (value: number) => {
          writes.push(value);
          top = Math.min(value, height - 400);
        },
      },
    });
    flushFrame();
    writes = [];
    return viewport;
  }

  beforeEach(() => {
    frame = null;
    writes = [];
    height = 1000;
    top = 600;
    vi.stubGlobal(
      "ResizeObserver",
      class {
        constructor(callback: () => void) {
          notifyResize = callback;
        }
        observe() {}
        disconnect() {}
      },
    );
    vi.stubGlobal(
      "requestAnimationFrame",
      vi.fn((callback: FrameRequestCallback) => {
        frame = callback;
        return 1;
      }),
    );
    vi.stubGlobal(
      "cancelAnimationFrame",
      vi.fn(() => {
        frame = null;
      }),
    );
  });
  afterEach(() => vi.unstubAllGlobals());

  it("ignores text-only renders and coalesces actual layout changes", () => {
    const view = render(<Conversation />);
    measure();
    view.rerender(<Conversation text="Many new hidden thinking tokens" />);
    expect(writes).toEqual([]);
    height = 1400;
    act(() => {
      notifyResize();
      notifyResize();
      notifyResize();
    });
    flushFrame();
    expect(writes).toEqual([1400]);
    expect(top).toBe(1000);
  });

  it("preserves manual reading until the user returns to the latest messages", () => {
    render(<Conversation />);
    const viewport = measure();
    top = 180;
    fireEvent.scroll(viewport);
    height = 1800;
    resize();
    expect(writes).toEqual([]);
    expect(top).toBe(180);
    expect(screen.getByText("Paused")).toBeTruthy();
    fireEvent.click(screen.getByRole("button", { name: "Latest messages" }));
    expect(top).toBe(1400);
    height = 2000;
    resize();
    expect(top).toBe(1600);
  });

  it("cancels an already scheduled follow when reasoning is opened", () => {
    const view = render(<Conversation />);
    measure();
    height = 1400;
    act(() => notifyResize());
    fireEvent.click(screen.getByRole("button", { name: "Inspect reasoning" }));
    flushFrame();
    expect(writes).toEqual([]);
    height = 1800;
    resize();
    expect(writes).toEqual([]);
    view.unmount();
    expect(frame).toBeNull();
  });

  it("does not resume following from incidental scroll events near the bottom", () => {
    render(<Conversation />);
    const viewport = measure();
    fireEvent.click(screen.getByRole("button", { name: "Inspect reasoning" }));
    fireEvent.scroll(viewport);
    expect(screen.getByText("Paused")).toBeTruthy();
    expect(screen.queryByRole("button", { name: "Latest messages" })).toBeNull();
    height = 1400;
    resize();
    expect(writes).toEqual([]);
    expect(top).toBe(600);
    expect(screen.getByRole("button", { name: "Latest messages" })).toBeTruthy();
  });

  it("hides the latest button after manually scrolling to the bottom, allowing fractional pixels", () => {
    render(<Conversation />);
    const viewport = measure();
    top = 120;
    fireEvent.scroll(viewport);
    expect(screen.getByRole("button", { name: "Latest messages" })).toBeTruthy();
    top = 599.5;
    fireEvent.scroll(viewport);
    expect(screen.queryByRole("button", { name: "Latest messages" })).toBeNull();
    expect(screen.getByText("Paused")).toBeTruthy();
  });

  it("hides the button when collapsed content or a larger viewport removes the overflow", () => {
    render(<Conversation />);
    const viewport = measure();
    top = 100;
    fireEvent.scroll(viewport);
    expect(screen.getByRole("button", { name: "Latest messages" })).toBeTruthy();
    height = 300;
    top = 0;
    resize();
    expect(screen.queryByRole("button", { name: "Latest messages" })).toBeNull();
    expect(writes).toEqual([]);
  });

  it.each(["wheel", "keyboard", "touch"])(
    "pauses on %s reading gestures before the next frame",
    (gesture) => {
      render(<Conversation />);
      const viewport = measure();
      if (gesture === "wheel") fireEvent.wheel(viewport, { deltaY: -10 });
      else if (gesture === "keyboard") fireEvent.keyDown(viewport, { key: "PageUp" });
      else fireEvent.touchStart(viewport);
      fireEvent.scroll(viewport);
      height = 1400;
      resize();
      expect(writes).toEqual([]);
      expect(screen.getByText("Paused")).toBeTruthy();
    },
  );
});
