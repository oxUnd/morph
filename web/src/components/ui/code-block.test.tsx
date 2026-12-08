import { fireEvent, render, screen, waitFor } from "@testing-library/react";
import { afterEach, expect, it, vi } from "vitest";
import { CodeBlock } from "./code-block";

afterEach(() => vi.unstubAllGlobals());

it("keeps long chat output collapsible while copying its entire content", async () => {
  const writeText = vi.fn().mockResolvedValue(undefined);
  vi.stubGlobal("navigator", { clipboard: { writeText } });
  const value = Array.from({ length: 80 }, (_, line) => `output line ${line + 1}`).join("\n");
  const view = render(<CodeBlock value={value} />);
  expect(view.container.querySelector("code")?.textContent).not.toContain("output line 80");
  fireEvent.click(screen.getByRole("button", { name: "Copy output" }));
  await waitFor(() => expect(writeText).toHaveBeenCalledWith(value));
  fireEvent.click(screen.getByRole("button", { name: "Show full output (80 lines)" }));
  expect(view.container.querySelector("code")?.textContent).toBe(value);
  fireEvent.click(screen.getByRole("button", { name: "Show less" }));
  expect(view.container.querySelector("code")?.textContent).not.toContain("output line 80");
});
