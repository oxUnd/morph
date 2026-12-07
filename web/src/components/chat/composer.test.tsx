import { fireEvent, render, screen } from "@testing-library/react";
import { describe, expect, it, vi } from "vitest";
import { Composer } from "./composer";

describe("running composer", () => {
  it("can inspect and remove a full quoted response without replacing the draft", () => {
    const remove = vi.fn(),
      change = vi.fn(),
      send = vi.fn().mockResolvedValue(undefined);
    const quote = { id: "reply", text: "Beginning\n\nMiddle\n\nEnd" };
    render(
      <Composer
        value="Follow-up"
        onChange={change}
        running={false}
        sending={false}
        stopping={false}
        onSend={send}
        onStop={vi.fn()}
        quote={quote}
        onRemoveQuote={remove}
      />,
    );
    fireEvent.click(screen.getByText("Quoting Morph's response"));
    expect(screen.getByRole("blockquote").textContent).toBe(quote.text);
    expect((screen.getByRole("textbox") as HTMLTextAreaElement).value).toBe("Follow-up");
    fireEvent.click(screen.getByRole("button", { name: "Remove quoted response" }));
    expect(remove).toHaveBeenCalledOnce();
    expect(change).not.toHaveBeenCalled();
  });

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
