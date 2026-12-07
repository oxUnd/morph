import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { act, fireEvent, render, screen, waitFor } from "@testing-library/react";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { api } from "@/lib/api";
import { clearAuth, setAuth } from "@/lib/auth";
import { queryKeys } from "@/lib/query-keys";
import type { ResponseRating } from "@/types/api";
import { ResponseActions } from "./response-actions";

let client: QueryClient;
beforeEach(() => {
  client = new QueryClient({ defaultOptions: { queries: { retry: false } } });
  vi.spyOn(api, "setResponseFeedback").mockImplementation(async (_session, _response, rating) => ({
    rating,
  }));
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

function actions(
  sessionId = "session",
  responseId = "turn:0",
  onQuote = vi.fn(),
  feedbackId: string | undefined = "7.digest",
  feedbackRating: ResponseRating = null,
) {
  return (
    <QueryClientProvider client={client}>
      <ResponseActions
        sessionId={sessionId}
        responseId={responseId}
        feedbackId={feedbackId}
        feedbackRating={feedbackRating}
        content={"First paragraph\n\nLast paragraph"}
        onQuote={onQuote}
      />
    </QueryClientProvider>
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
  it("saves exclusive, cancellable ratings through the server and updates cached history", async () => {
    client.setQueryData(queryKeys.messages("session"), {
      pages: [
        { items: [{ id: 9, feedback_id: "9.other", feedback_rating: "up" }] },
        { items: [{ id: 7, feedback_id: "7.digest", feedback_rating: null }] },
      ],
      pageParams: [0, 9],
    });
    const view = render(actions());
    const helpful = () => screen.getByRole("button", { name: "Helpful response" });
    const unhelpful = () => screen.getByRole("button", { name: "Unhelpful response" });
    fireEvent.click(helpful());
    expect(helpful().getAttribute("disabled")).not.toBeNull();
    await waitFor(() => expect(helpful().getAttribute("aria-pressed")).toBe("true"));
    expect(api.setResponseFeedback).toHaveBeenLastCalledWith("session", "7.digest", "up");
    fireEvent.click(unhelpful());
    await waitFor(() => expect(unhelpful().getAttribute("aria-pressed")).toBe("true"));
    expect(helpful().getAttribute("aria-pressed")).toBe("false");
    expect(api.setResponseFeedback).toHaveBeenLastCalledWith("session", "7.digest", "down");
    expect(client.getQueryData(queryKeys.messages("session"))).toMatchObject({
      pages: [
        { items: [{ feedback_id: "9.other", feedback_rating: "up" }] },
        { items: [{ feedback_id: "7.digest", feedback_rating: "down" }] },
      ],
      pageParams: [0, 9],
    });
    fireEvent.click(unhelpful());
    await waitFor(() => expect(unhelpful().getAttribute("aria-pressed")).toBe("false"));
    expect(api.setResponseFeedback).toHaveBeenLastCalledWith("session", "7.digest", null);
    view.rerender(actions("session", "turn:0", vi.fn(), "7.digest", "up"));
    expect(helpful().getAttribute("aria-pressed")).toBe("true");
    expect(Object.keys(localStorage).some((key) => key.startsWith("morph.response-rating:"))).toBe(
      false,
    );
  });
  it("preserves the saved rating on failure and supports retry", async () => {
    vi.mocked(api.setResponseFeedback).mockRejectedValueOnce(new Error("Offline"));
    render(actions("session", "turn:0", vi.fn(), "7.digest", "up"));
    const unhelpful = screen.getByRole("button", { name: "Unhelpful response" });
    fireEvent.click(unhelpful);
    expect((await screen.findByRole("alert")).textContent).toContain("Offline");
    expect(
      screen.getByRole("button", { name: "Helpful response" }).getAttribute("aria-pressed"),
    ).toBe("true");
    expect(unhelpful.getAttribute("aria-pressed")).toBe("false");
    fireEvent.click(unhelpful);
    await waitFor(() => expect(unhelpful.getAttribute("aria-pressed")).toBe("true"));
    expect(screen.queryByRole("alert")).toBeNull();
  });
  it("waits for a persisted response identity while retaining copy and quote", () => {
    // Empty IDs represent a live answer before history synchronization.
    render(actions("session", "turn:0", vi.fn(), ""));
    const helpful = screen.getByRole("button", { name: "Helpful response" });
    expect(helpful.getAttribute("disabled")).not.toBeNull();
    fireEvent.click(helpful);
    expect(api.setResponseFeedback).not.toHaveBeenCalled();
    expect(
      screen.getByRole("button", { name: "Copy response" }).getAttribute("disabled"),
    ).toBeNull();
  });
  it("ignores a late save after moving to another answer", async () => {
    let finish!: (result: { rating: ResponseRating }) => void;
    vi.mocked(api.setResponseFeedback).mockReturnValueOnce(
      new Promise((resolve) => {
        finish = resolve;
      }),
    );
    const view = render(actions());
    fireEvent.click(screen.getByRole("button", { name: "Helpful response" }));
    await waitFor(() => expect(api.setResponseFeedback).toHaveBeenCalledTimes(1));
    view.rerender(actions("other-session", "other:0", vi.fn(), "9.other"));
    await act(async () => finish({ rating: "up" }));
    expect(
      screen.getByRole("button", { name: "Helpful response" }).getAttribute("aria-pressed"),
    ).toBe("false");
  });
  it("does not repopulate another account's cache with a late save", async () => {
    let finish!: (result: { rating: ResponseRating }) => void;
    vi.mocked(api.setResponseFeedback).mockReturnValueOnce(
      new Promise((resolve) => {
        finish = resolve;
      }),
    );
    render(actions());
    fireEvent.click(screen.getByRole("button", { name: "Helpful response" }));
    await waitFor(() => expect(api.setResponseFeedback).toHaveBeenCalledTimes(1));
    act(() => {
      client.clear();
      setAuth("other-token", "bob");
    });
    await act(async () => finish({ rating: "up" }));
    expect(client.getQueryData(queryKeys.messages("session"))).toBeUndefined();
    expect(
      screen.getByRole("button", { name: "Helpful response" }).getAttribute("aria-pressed"),
    ).toBe("false");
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
