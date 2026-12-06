import { fireEvent, render, screen } from "@testing-library/react";
import { useState } from "react";
import { afterEach, describe, expect, it, vi } from "vitest";
import { VideoClipRange } from "./video-clip-range";

function Range() {
  const [value, setValue] = useState({ start: 2, end: 8 });
  return (
    <>
      <VideoClipRange
        duration={10}
        value={value}
        disabled={false}
        onChange={setValue}
        onPreview={vi.fn()}
      />
      <output aria-label="Selected range">{JSON.stringify(value)}</output>
    </>
  );
}
afterEach(() => vi.unstubAllGlobals());
describe("video clip timeline", () => {
  it("moves either boundary by keyboard and keeps the range inside the video", () => {
    render(<Range />);
    fireEvent.keyDown(screen.getByRole("slider", { name: "Clip start" }), {
      key: "ArrowRight",
      shiftKey: true,
    });
    expect(screen.getByLabelText("Selected range").textContent).toBe('{"start":3,"end":8}');
    fireEvent.keyDown(screen.getByRole("slider", { name: "Clip end" }), { key: "End" });
    expect(screen.getByLabelText("Selected range").textContent).toBe('{"start":3,"end":10}');
    fireEvent.keyDown(screen.getByRole("button", { name: "Move selected video range" }), {
      key: "Home",
    });
    expect(screen.getByLabelText("Selected range").textContent).toBe('{"start":0,"end":7}');
  });

  it("drags the start to a later point and moves the whole range without changing its length", () => {
    vi.stubGlobal("PointerEvent", MouseEvent);
    render(<Range />);
    const timeline = screen.getByRole("group", { name: "Video clip timeline" });
    vi.spyOn(timeline, "getBoundingClientRect").mockReturnValue({ left: 0, width: 100 } as DOMRect);
    const start = screen.getByRole("slider", { name: "Clip start" });
    Object.defineProperty(start, "setPointerCapture", { value: vi.fn() });
    fireEvent.pointerDown(start, { clientX: 20 });
    fireEvent.pointerMove(start, { clientX: 45 });
    fireEvent.pointerUp(start);
    expect(screen.getByLabelText("Selected range").textContent).toBe('{"start":4.5,"end":8}');
    const selected = screen.getByRole("button", { name: "Move selected video range" });
    Object.defineProperty(selected, "setPointerCapture", { value: vi.fn() });
    fireEvent.pointerDown(selected, { clientX: 50 });
    fireEvent.pointerMove(selected, { clientX: 100 });
    fireEvent.pointerUp(selected);
    expect(screen.getByLabelText("Selected range").textContent).toBe('{"start":6.5,"end":10}');
  });
});
