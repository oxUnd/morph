import { fireEvent, render } from "@testing-library/react";
import { createRef } from "react";
import { describe, expect, it, vi } from "vitest";
import { CanvasTextarea } from "./canvas-textarea";

function setup(value: string) {
  const inputRef = createRef<HTMLTextAreaElement>();
  const onText = vi.fn();
  const element = (text: string, disabled = false) => (
    <CanvasTextarea
      inputRef={inputRef}
      aria-label="Shared text"
      value={text}
      onText={onText}
      disabled={disabled}
    />
  );
  const view = render(element(value));
  const input = inputRef.current;
  if (!input) throw new Error("Expected an input");
  input.focus();
  return {
    input,
    onText,
    update: (text: string, disabled = false) => view.rerender(element(text, disabled)),
  };
}

describe("shared canvas typing", () => {
  it("preserves selection and scroll through remote inserts and removals", () => {
    const { input, onText, update } = setup("wide shot");
    input.setSelectionRange(5, 9, "backward");
    input.scrollTop = 14;
    update("a wide shot!");
    expect(input.selectionStart).toBe(7);
    expect(input.selectionEnd).toBe(11);
    expect(input.selectionDirection).toBe("backward");
    expect(input.scrollTop).toBe(14);
    update("shot!");
    expect(input.selectionStart).toBe(0);
    expect(input.selectionEnd).toBe(4);
    expect(onText).not.toHaveBeenCalled();
  });
  it("keeps an IME preedit local and publishes the result together with the latest remote text", () => {
    const { input, onText, update } = setup("海");
    fireEvent.compositionStart(input);
    fireEvent.change(input, { target: { value: "海bian" } });
    update("夏日海");
    expect(input.value).toBe("海bian");
    expect(onText).not.toHaveBeenCalled();
    fireEvent.change(input, { target: { value: "海边" } });
    fireEvent.compositionEnd(input, { data: "边" });
    expect(input.value).toBe("夏日海边");
    expect(onText).toHaveBeenCalledTimes(1);
    expect(onText).toHaveBeenCalledWith("夏日海边");
  });
  it("drops an unfinished composition on loss of edit permission", () => {
    const { input, onText, update } = setup("old");
    fireEvent.compositionStart(input);
    fireEvent.change(input, { target: { value: "pending" } });
    update("current", true);
    fireEvent.compositionEnd(input);
    expect(input.value).toBe("current");
    expect(onText).not.toHaveBeenCalled();
  });
});
