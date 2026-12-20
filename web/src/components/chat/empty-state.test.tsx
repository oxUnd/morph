import { fireEvent, render, screen } from "@testing-library/react";
import { expect, it, vi } from "vitest";
import { EmptyState } from "./empty-state";

it("passes each creative starter to the draft exactly as displayed", () => {
  const onPick = vi.fn();
  render(<EmptyState onPick={onPick} />);
  const starters = screen.getAllByRole("button");
  expect(starters).toHaveLength(3);
  for (const [index, topic] of [/poster/i, /film/i, /Canvas/].entries()) {
    const button = screen.getByRole("button", { name: topic });
    fireEvent.click(button);
    expect(onPick).toHaveBeenNthCalledWith(index + 1, button.textContent);
  }
});
