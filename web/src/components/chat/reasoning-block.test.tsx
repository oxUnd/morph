import { act, fireEvent, render, screen } from "@testing-library/react";
import { afterEach, describe, expect, it, vi } from "vitest";
import { ReasoningBlock } from "./reasoning-block";

describe("reasoning reader", () => {
  afterEach(() => {
    vi.restoreAllMocks();
    vi.unstubAllGlobals();
  });

  it.each([
    ["thought", "Thinking"],
    ["reflection", "Reflection"],
    ["reasoning", "Reasoning"],
  ] as const)("shows short %s inline and expands multiline text on demand", (source, label) => {
    const inspect = vi.fn();
    const view = render(
      <ReasoningBlock text="First thought" source={source} streaming onInspect={inspect} />,
    );
    expect(screen.queryByRole("button")).toBeNull();
    expect(screen.getByText("First thought")).toBeTruthy();
    expect(screen.getByRole("img", { name: label })).toBeTruthy();
    expect(screen.queryByText(label)).toBeNull();
    view.rerender(
      <ReasoningBlock
        text={"More thoughts\n".repeat(2000)}
        source={source}
        streaming
        onInspect={inspect}
      />,
    );
    expect(screen.queryByText(label)).toBeNull();
    expect(screen.queryByRole("region")).toBeNull();
    expect(inspect).not.toHaveBeenCalled();
    const toggle = screen.getByRole("button", { name: `${label} In progress` });
    expect(toggle.getAttribute("aria-expanded")).toBe("false");
    fireEvent.click(toggle);
    expect(inspect).toHaveBeenCalledOnce();
    expect(toggle.getAttribute("aria-expanded")).toBe("true");
    const line = document.getElementById(toggle.getAttribute("aria-controls") ?? "");
    expect(line?.textContent).toBe("More thoughts\n".repeat(2000).trim());
    expect(line?.classList.contains("whitespace-pre-wrap")).toBe(true);
    expect(screen.queryByRole("region")).toBeNull();
    expect(screen.getAllByRole("button")).toHaveLength(1);
    fireEvent.click(toggle);
    expect(line?.classList.contains("truncate")).toBe(true);
  });

  function mockOverflow() {
    vi.spyOn(Element.prototype, "clientWidth", "get").mockReturnValue(100);
    return vi.spyOn(Element.prototype, "scrollWidth", "get").mockReturnValue(200);
  }

  it("adapts a single line to the panel width", () => {
    let resize!: () => void;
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
    const width = mockOverflow();
    render(
      <ReasoningBlock text="Preview" source="reasoning" streaming={false} onInspect={vi.fn()} />,
    );
    expect(screen.getByRole("button", { name: "Reasoning" })).toBeTruthy();
    width.mockReturnValue(100);
    act(() => resize());
    expect(screen.queryByRole("button")).toBeNull();
    expect(screen.getByText("Preview")).toBeTruthy();
  });

  it("keeps the same expanded text in place through streaming and completion", () => {
    mockOverflow();
    const inspect = vi.fn();
    const view = render(
      <ReasoningBlock text="Start" source="thought" streaming onInspect={inspect} />,
    );
    const line = screen.getByText("Start");
    fireEvent.click(screen.getByRole("button", { name: "Thinking In progress" }));
    view.rerender(
      <ReasoningBlock
        text="Start and finish"
        source="thought"
        streaming={false}
        onInspect={inspect}
      />,
    );
    expect(screen.getByText("Start and finish")).toBe(line);
    expect(screen.getByRole("button", { name: "Thinking" }).getAttribute("aria-expanded")).toBe(
      "true",
    );
    expect(screen.queryByText("Thinking")).toBeNull();
  });
});
