import { act, fireEvent, render, screen, waitFor } from "@testing-library/react";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { clearAuth, setAuth } from "@/lib/auth";
import { ResponseActions } from "./response-actions";

beforeEach(() => {
  localStorage.clear();
  setAuth("private-token", "alice");
  vi.stubGlobal("navigator", { clipboard: { writeText: vi.fn().mockResolvedValue(undefined) } });
  Object.defineProperty(HTMLDialogElement.prototype, "showModal", {
    configurable: true,
    value: function (this: HTMLDialogElement) {
      this.setAttribute("open", "");
    },
  });
});
afterEach(() => {
  vi.restoreAllMocks();
  vi.unstubAllGlobals();
  act(() => clearAuth());
});

function actions(sessionId = "session", responseId = "turn:0", onQuote = vi.fn()) {
  return (
    <ResponseActions
      sessionId={sessionId}
      responseId={responseId}
      content={"First paragraph\n\nLast paragraph"}
      onQuote={onQuote}
    />
  );
}

describe("response footer", () => {
  it("copies and quotes the entire original Markdown response", async () => {
    const quote = vi.fn();
    render(actions("session", "turn:0", quote));
    fireEvent.click(screen.getByRole("button", { name: "Copy response" }));
    await screen.findByText("Copied");
    expect(navigator.clipboard.writeText).toHaveBeenCalledWith("First paragraph\n\nLast paragraph");
    fireEvent.click(screen.getByRole("button", { name: "Quote entire response" }));
    expect(quote).toHaveBeenCalledWith({ id: "turn:0", text: "First paragraph\n\nLast paragraph" });
  });
  it("reports clipboard failures without claiming a successful copy", async () => {
    vi.mocked(navigator.clipboard.writeText).mockRejectedValueOnce(new Error("Denied"));
    render(actions());
    fireEvent.click(screen.getByRole("button", { name: "Copy response" }));
    expect((await screen.findByRole("alert")).textContent).toContain("Could not copy");
    expect(screen.queryByText("Copied")).toBeNull();
  });
  it("stores exclusive, cancellable ratings scoped by user, session and response", () => {
    const view = render(actions());
    const helpful = () => screen.getByRole("button", { name: "Helpful response" });
    const unhelpful = () => screen.getByRole("button", { name: "Unhelpful response" });
    fireEvent.click(helpful());
    expect(helpful().getAttribute("aria-pressed")).toBe("true");
    fireEvent.click(unhelpful());
    expect(helpful().getAttribute("aria-pressed")).toBe("false");
    expect(unhelpful().getAttribute("aria-pressed")).toBe("true");
    view.rerender(actions("other-session"));
    expect(unhelpful().getAttribute("aria-pressed")).toBe("false");
    view.rerender(actions());
    expect(unhelpful().getAttribute("aria-pressed")).toBe("true");
    act(() => setAuth("other-private-token", "bob"));
    expect(unhelpful().getAttribute("aria-pressed")).toBe("false");
    act(() => setAuth("private-token", "alice"));
    expect(unhelpful().getAttribute("aria-pressed")).toBe("true");
    fireEvent.click(unhelpful());
    expect(unhelpful().getAttribute("aria-pressed")).toBe("false");
  });
  it("keeps feedback usable and explains when browser storage fails", () => {
    render(actions());
    vi.spyOn(Storage.prototype, "setItem").mockImplementation(() => {
      throw new Error("Blocked");
    });
    fireEvent.click(screen.getByRole("button", { name: "Helpful response" }));
    expect(
      screen.getByRole("button", { name: "Helpful response" }).getAttribute("aria-pressed"),
    ).toBe("true");
    expect(screen.getByRole("alert").textContent).toContain("could not be saved");
  });
  it("opens scoped sharing with images opt-in and can close it", async () => {
    render(actions());
    fireEvent.click(screen.getByRole("button", { name: "Share response" }));
    const dialog = screen.getByRole("dialog", { name: "Share this response" });
    expect(dialog.textContent).toContain("Only this response is included");
    expect((screen.getByRole("checkbox") as HTMLInputElement).checked).toBe(false);
    fireEvent.click(screen.getByRole("button", { name: "Copy text" }));
    await waitFor(() =>
      expect(navigator.clipboard.writeText).toHaveBeenCalledWith(
        "First paragraph\n\nLast paragraph",
      ),
    );
    fireEvent.click(screen.getByRole("button", { name: "Close sharing" }));
    expect(screen.queryByRole("dialog")).toBeNull();
  });
});
