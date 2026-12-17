import { fireEvent, render, screen } from "@testing-library/react";
import { expect, it, vi } from "vitest";
import { CanvasStore } from "@/lib/canvas-store";
import { CanvasCut } from "./canvas-cut";

vi.mock("./canvas-video-editor", () => ({ default: () => <span>Timeline</span> }));

it("keeps video editing in the board and leaves Chat interactive", async () => {
  const onClose = vi.fn();
  const store = new CanvasStore("session");
  render(
    <>
      <button type="button">Chat</button>
      <div data-testid="board">
        <CanvasCut request={{ files: [], library: [] }} store={store} onClose={onClose} visible />
      </div>
    </>,
  );
  const timeline = await screen.findByText("Timeline");
  const editor = screen.getByRole("region");
  expect(screen.getByTestId("board").contains(timeline)).toBe(true);
  expect(screen.queryByRole("dialog")).toBeNull();
  expect(document.activeElement).toBe(editor);
  const chat = screen.getByRole("button", { name: "Chat" });
  chat.focus();
  expect(document.activeElement).toBe(chat);
  fireEvent.keyDown(chat, { key: "Escape" });
  fireEvent.keyDown(editor, { key: "Escape", isComposing: true });
  expect(onClose).not.toHaveBeenCalled();
  fireEvent.keyDown(editor, { key: "Escape" });
  expect(onClose).toHaveBeenCalledOnce();
});
