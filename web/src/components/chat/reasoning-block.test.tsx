import { act, fireEvent, render, screen } from "@testing-library/react";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { ReasoningBlock } from "./reasoning-block";

describe("reasoning reader", () => {
  beforeEach(() => vi.useFakeTimers());
  afterEach(() => vi.useRealTimers());

  it.each([
    ["thought", "Thinking"],
    ["reasoning", "Reasoning"],
  ] as const)("keeps %s deltas out of the collapsed transcript", (source, label) => {
    const inspect = vi.fn();
    const view = render(
      <ReasoningBlock text="First thought" source={source} streaming onInspect={inspect} />,
    );
    const toggle = screen.getByRole("button", { name: `${label} In progress` });
    expect(toggle.getAttribute("aria-expanded")).toBe("false");
    expect(screen.queryByText("First thought")).toBeNull();
    view.rerender(
      <ReasoningBlock
        text={"More thoughts ".repeat(2000)}
        source={source}
        streaming
        onInspect={inspect}
      />,
    );
    act(() => vi.advanceTimersByTime(1000));
    expect(screen.queryByRole("region")).toBeNull();
    expect(inspect).not.toHaveBeenCalled();
    fireEvent.click(toggle);
    expect(inspect).toHaveBeenCalledOnce();
    expect(screen.getByRole("region", { name: `${label} text` }).textContent).toBe(
      "More thoughts ".repeat(2000),
    );
  });

  it("batches live text, preserves the reading position, and flushes completion", () => {
    const inspect = vi.fn();
    const view = render(
      <ReasoningBlock text="Start" source="reasoning" streaming onInspect={inspect} />,
    );
    fireEvent.click(screen.getByRole("button", { name: "Reasoning In progress" }));
    const reader = screen.getByRole("region", { name: "Reasoning text" });
    reader.scrollTop = 120;
    for (let index = 1; index <= 40; index += 1) {
      view.rerender(
        <ReasoningBlock text={`Start ${index}`} source="reasoning" streaming onInspect={inspect} />,
      );
    }
    act(() => vi.advanceTimersByTime(249));
    expect(reader.textContent).toBe("Start");
    act(() => vi.advanceTimersByTime(1));
    expect(reader.textContent).toBe("Start 40");
    expect(reader.scrollTop).toBe(120);
    view.rerender(
      <ReasoningBlock
        text="Complete, including the final delta"
        source="reasoning"
        streaming={false}
        onInspect={inspect}
      />,
    );
    expect(reader.textContent).toBe("Complete, including the final delta");
    expect(reader.scrollTop).toBe(120);
    expect(screen.getByRole("button", { name: "Reasoning" }).getAttribute("aria-expanded")).toBe(
      "true",
    );
    Object.defineProperty(reader, "scrollHeight", { value: 2000 });
    fireEvent.click(screen.getByRole("button", { name: "Jump to latest" }));
    expect(reader.scrollTop).toBe(2000);
  });

  it("copies the full current text even before the next display update", async () => {
    const writeText = vi.fn().mockResolvedValue(undefined);
    Object.defineProperty(navigator, "clipboard", { configurable: true, value: { writeText } });
    const inspect = vi.fn();
    const view = render(
      <ReasoningBlock text="Start" source="thought" streaming onInspect={inspect} />,
    );
    fireEvent.click(screen.getByRole("button", { name: "Thinking In progress" }));
    view.rerender(
      <ReasoningBlock
        text="Start and all new text"
        source="thought"
        streaming
        onInspect={inspect}
      />,
    );
    expect(screen.getByRole("region").textContent).toBe("Start");
    await act(async () => fireEvent.click(screen.getByRole("button", { name: "Copy thinking" })));
    expect(writeText).toHaveBeenCalledWith("Start and all new text");
    fireEvent.click(screen.getByRole("button", { name: "Thinking In progress" }));
    expect(screen.queryByRole("region")).toBeNull();
    expect(vi.getTimerCount()).toBe(0);
  });
});
