import { act, fireEvent, render, screen } from "@testing-library/react";
import { useState } from "react";
import { describe, expect, it, vi } from "vitest";
import { CanvasZoom } from "./canvas-zoom";

function Control({
  initial,
  onFit,
  onZoom,
}: {
  initial: number;
  onFit: () => void;
  onZoom: (zoom: number) => void;
}) {
  const [zoom, setZoom] = useState(initial);
  return (
    <CanvasZoom
      zoom={zoom}
      onFit={onFit}
      onZoom={(value) => {
        onZoom(value);
        setZoom(value);
      }}
    />
  );
}

function setup(initial = 0.94) {
  const onFit = vi.fn();
  const onZoom = vi.fn();
  render(<Control initial={initial} onFit={onFit} onZoom={onZoom} />);
  return { input: screen.getByRole("textbox", { name: "Canvas zoom percentage" }), onFit, onZoom };
}

describe("canvas zoom controls", () => {
  it("steps from an arbitrary fit percentage through fixed magnifications and their limits", () => {
    const { input } = setup();
    const increase = screen.getByRole("button", { name: "Zoom in" });
    const decrease = screen.getByRole("button", { name: "Zoom out" });
    expect(input).toHaveProperty("value", "94");
    for (const percent of [100, 200, 300]) {
      fireEvent.click(increase);
      expect(input).toHaveProperty("value", String(percent));
    }
    expect(increase).toHaveProperty("disabled", true);
    for (const percent of [200, 100, 50, 25, 15]) {
      fireEvent.click(decrease);
      expect(input).toHaveProperty("value", String(percent));
    }
    expect(decrease).toHaveProperty("disabled", true);
  });

  it.each([
    ["125", "125"],
    [" 80% ", "80"],
    ["72.5", "72.5"],
    ["999", "300"],
    ["0", "15"],
    ["-10", "15"],
  ])("applies %s on blur and bounds the result to %s percent", (value, expected) => {
    const { input } = setup();
    fireEvent.focus(input);
    fireEvent.change(input, { target: { value } });
    fireEvent.blur(input);
    expect(input).toHaveProperty("value", expected);
  });

  it.each(["", " ", "invalid", "Infinity", "1e309", "25%%"])(
    "restores the current scale for invalid input %s",
    (value) => {
      const { input, onZoom } = setup();
      fireEvent.focus(input);
      fireEvent.change(input, { target: { value } });
      fireEvent.blur(input);
      expect(input).toHaveProperty("value", "94");
      expect(onZoom).not.toHaveBeenCalled();
    },
  );

  it("applies with Enter, cancels with Escape and keeps Fit all available", () => {
    const { input, onZoom, onFit } = setup();
    act(() => input.focus());
    fireEvent.change(input, { target: { value: "175" } });
    fireEvent.keyDown(input, { key: "Enter" });
    expect(input).toHaveProperty("value", "175");
    expect(onZoom).toHaveBeenCalledExactlyOnceWith(1.75);
    act(() => input.focus());
    fireEvent.change(input, { target: { value: "250" } });
    fireEvent.keyDown(input, { key: "Escape" });
    expect(input).toHaveProperty("value", "175");
    expect(onZoom).toHaveBeenCalledTimes(1);
    fireEvent.click(screen.getByRole("button", { name: "Fit all canvas items" }));
    expect(onFit).toHaveBeenCalledOnce();
  });

  it("leaves the exact viewport scale unchanged when focusing and blurring without editing", () => {
    const { input, onZoom } = setup(0.94321);
    fireEvent.focus(input);
    fireEvent.blur(input);
    expect(input).toHaveProperty("value", "94.32");
    expect(onZoom).not.toHaveBeenCalled();
  });
});
