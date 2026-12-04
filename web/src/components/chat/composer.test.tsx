import { fireEvent, render, screen } from "@testing-library/react";
import { describe, expect, it, vi } from "vitest";
import { Composer } from "./composer";

describe("running composer", () => {
  it("accepts feedback while running and gives stopping its own control", () => {
    const send = vi.fn().mockResolvedValue(undefined),
      stop = vi.fn().mockResolvedValue(undefined),
      change = vi.fn();
    render(
      <Composer
        value="Correction"
        onChange={change}
        running
        sending={false}
        stopping={false}
        onSend={send}
        onStop={stop}
      />,
    );
    const input = screen.getByRole("textbox", { name: "Feedback for current turn" });
    expect((input as HTMLTextAreaElement).disabled).toBe(false);
    fireEvent.change(input, { target: { value: "More context" } });
    expect(change).toHaveBeenCalledWith("More context");
    fireEvent.click(screen.getByRole("button", { name: "Send feedback" }));
    expect(send).toHaveBeenCalledWith("Correction");
    fireEvent.click(screen.getByRole("button", { name: "Stop" }));
    expect(stop).toHaveBeenCalled();
  });
});
