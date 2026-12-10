import { fireEvent, render, screen, waitFor, within } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { FileContext } from "@/lib/file-context";
import type { ManagedFile } from "@/lib/files";
import { FileActions } from "./file-actions";

const file: ManagedFile = {
  root: "output",
  path: "cat.jpg",
  name: "cat.jpg",
  type: "file",
  mime: "image/jpeg",
  size_bytes: 1024,
  modified_at: 1,
  generation: { prompt: "A schnauzer puppy.\n\n暖色背景，柔和光线。", tool: "img_gen" },
};

beforeEach(() => {
  // JSDOM has no layout; give the trigger and its clipping ancestor visible bounds.
  vi.spyOn(HTMLElement.prototype, "clientWidth", "get").mockReturnValue(1024);
  vi.spyOn(HTMLElement.prototype, "clientHeight", "get").mockReturnValue(768);
  vi.spyOn(HTMLElement.prototype, "getBoundingClientRect").mockImplementation(function (
    this: HTMLElement,
  ) {
    return this.tagName !== "BUTTON" ? new DOMRect(0, 0, 1024, 768) : new DOMRect(32, 200, 32, 32);
  });
});

afterEach(() => vi.unstubAllGlobals());

function actions(retryGeneration = vi.fn().mockResolvedValue(undefined), selected = file) {
  const view = render(
    <FileContext
      value={{ sessionId: "s", visible: false, open: vi.fn(), close: vi.fn(), retryGeneration }}
    >
      <div style={{ overflow: "hidden" }}>
        <FileActions file={selected} generated />
      </div>
      <button type="button">Outside</button>
    </FileContext>,
  );
  return { ...view, retryGeneration };
}

describe("generation prompt", () => {
  it("opens outside clipped containers, copies exact text and dismisses with Escape or an outside click", async () => {
    const user = userEvent.setup();
    const { container } = actions();
    const trigger = screen.getByRole("button", { name: "View generation prompt" });
    await user.hover(trigger);
    expect(screen.queryByRole("dialog")).toBeNull();
    await user.click(trigger);
    const dialog = screen.getByRole("dialog", { name: "Generation prompt" });
    expect(container.contains(dialog)).toBe(false);
    expect(dialog.textContent).toContain(file.generation?.prompt);
    const write = vi.spyOn(navigator.clipboard, "writeText").mockResolvedValue();
    await user.click(within(dialog).getByRole("button", { name: "Copy generation prompt" }));
    expect(write).toHaveBeenCalledExactlyOnceWith(file.generation?.prompt);
    expect(within(dialog).getByText("Copied")).toBeTruthy();
    await user.keyboard("{Escape}");
    expect(screen.queryByRole("dialog")).toBeNull();
    expect(document.activeElement).toBe(trigger);
    await user.click(trigger);
    await user.click(screen.getByRole("button", { name: "Outside" }));
    expect(screen.queryByRole("dialog")).toBeNull();
  });

  it("reports clipboard failure without losing the prompt", async () => {
    const user = userEvent.setup();
    actions();
    vi.spyOn(navigator.clipboard, "writeText").mockRejectedValue(new Error("Denied"));
    await user.click(screen.getByRole("button", { name: "View generation prompt" }));
    await user.click(screen.getByRole("button", { name: "Copy generation prompt" }));
    expect(screen.getByRole("alert").textContent).toContain("Could not copy");
    expect(screen.getByRole("dialog").textContent).toContain(file.generation?.prompt);
  });

  it("sends one generation request, keeps the prompt after failure and closes after a successful retry", async () => {
    let reject!: (reason: Error) => void;
    const retry = vi
      .fn()
      .mockImplementationOnce(
        () =>
          new Promise((_resolve, fail) => {
            reject = fail;
          }),
      )
      .mockResolvedValue(undefined);
    actions(retry);
    fireEvent.click(screen.getByRole("button", { name: "View generation prompt" }));
    const button = screen.getByRole("button", { name: "Retry generation" });
    fireEvent.click(button);
    fireEvent.click(button);
    expect(retry).toHaveBeenCalledExactlyOnceWith(file);
    expect((button as HTMLButtonElement).disabled).toBe(true);
    reject(new Error("Generation request failed"));
    await waitFor(() => expect(screen.getByRole("alert").textContent).toContain("request failed"));
    expect(screen.getByRole("dialog").textContent).toContain(file.generation?.prompt);
    fireEvent.click(button);
    await waitFor(() => expect(screen.queryByRole("dialog")).toBeNull());
    expect(retry).toHaveBeenCalledTimes(2);
  });

  it("disables copy and retry when the original prompt is unavailable", () => {
    const { retryGeneration } = actions(undefined, { ...file, generation: undefined });
    fireEvent.click(screen.getByRole("button", { name: "View generation prompt" }));
    expect(screen.getByText("The generation prompt is unavailable for this file.")).toBeTruthy();
    const copy = screen.getByRole("button", { name: "Copy generation prompt" });
    const retry = screen.getByRole("button", { name: "Retry generation" });
    expect((copy as HTMLButtonElement).disabled).toBe(true);
    expect((retry as HTMLButtonElement).disabled).toBe(true);
    fireEvent.click(retry);
    expect(retryGeneration).not.toHaveBeenCalled();
  });
});
