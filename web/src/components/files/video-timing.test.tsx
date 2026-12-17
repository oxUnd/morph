import { fireEvent, render, screen } from "@testing-library/react";
import { useState } from "react";
import { afterEach, describe, expect, it, vi } from "vitest";
import VideoTiming from "./video-timing";

function Range() {
  const [value, setValue] = useState({ start: 2, end: 8 });
  return (
    <>
      <VideoTiming
        src="blob:test"
        name="test.mp4"
        layout="upload"
        info={{ duration_seconds: 10 }}
        start={value.start}
        length={value.end - value.start}
        disabled={false}
        onChange={({ start_time, duration }) =>
          setValue({ start: start_time, end: start_time + (duration ?? 0) })
        }
      />
      <output aria-label="Selected range">{JSON.stringify(value)}</output>
    </>
  );
}
function setup() {
  vi.stubGlobal(
    "ResizeObserver",
    class {
      observe() {}
      unobserve() {}
      disconnect() {}
    },
  );
  vi.spyOn(HTMLCanvasElement.prototype, "getContext").mockReturnValue(null);
  const { container } = render(<Range />);
  const video = container.querySelector("video") as HTMLVideoElement;
  Object.defineProperty(video, "duration", { value: 10 });
  fireEvent.loadedMetadata(video);
}
afterEach(() => {
  vi.restoreAllMocks();
  vi.unstubAllGlobals();
});
describe("video clip timeline", () => {
  it("moves either boundary by keyboard and keeps the range inside the video", () => {
    setup();
    fireEvent.keyDown(screen.getByRole("slider", { name: "Clip start" }), {
      key: "ArrowRight",
      shiftKey: true,
    });
    expect(screen.getByLabelText("Selected range").textContent).toBe('{"start":3,"end":8}');
    screen.getByRole("slider", { name: "Clip end" }).focus();
    fireEvent.keyDown(screen.getByRole("slider", { name: "Clip end" }), { key: "End" });
    expect(screen.getByLabelText("Selected range").textContent).toBe('{"start":3,"end":10}');
    fireEvent.keyDown(screen.getByRole("button", { name: "Move selected video range" }), {
      key: "Home",
    });
    expect(screen.getByLabelText("Selected range").textContent).toBe('{"start":0,"end":7}');
  });

  it("sets the start to a later point and moves the whole range without changing its length", () => {
    vi.stubGlobal("PointerEvent", MouseEvent);
    setup();
    const start = screen.getByLabelText("Start (s)");
    fireEvent.change(start, { target: { value: "4.5" } });
    fireEvent.blur(start);
    expect(screen.getByLabelText("Selected range").textContent).toBe('{"start":4.5,"end":8}');
    const selected = screen.getByRole("button", { name: "Move selected video range" });
    vi.spyOn(selected, "getBoundingClientRect").mockReturnValue({ width: 35 } as DOMRect);
    Object.defineProperty(selected, "setPointerCapture", { value: vi.fn() });
    fireEvent.pointerDown(selected, { clientX: 50 });
    fireEvent.pointerMove(selected, { clientX: 100 });
    fireEvent.pointerUp(selected);
    expect(screen.getByLabelText("Selected range").textContent).toBe('{"start":6.5,"end":10}');
  });
});
