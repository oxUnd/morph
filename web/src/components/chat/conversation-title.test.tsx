import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { fireEvent, render, screen, waitFor } from "@testing-library/react";
import { afterEach, describe, expect, it, vi } from "vitest";
import { api } from "@/lib/api";
import { ConversationTitle } from "./conversation-title";

afterEach(() => vi.restoreAllMocks());
function title() {
  const client = new QueryClient();
  render(
    <QueryClientProvider client={client}>
      <ConversationTitle sessionId="session" title="Original title" />
    </QueryClientProvider>,
  );
  fireEvent.click(screen.getByRole("button", { name: "Rename conversation" }));
  return client;
}

describe("conversation title editing", () => {
  it("saves the trimmed title and refreshes the sidebar through the existing API", async () => {
    const rename = vi.spyOn(api, "renameSession").mockResolvedValue(undefined);
    const client = title();
    const refresh = vi.spyOn(client, "invalidateQueries");
    fireEvent.change(screen.getByRole("textbox", { name: "Conversation title" }), {
      target: { value: "  New title  " },
    });
    fireEvent.click(screen.getByRole("button", { name: "Save conversation title" }));
    await waitFor(() => expect(screen.queryByRole("textbox")).toBeNull());
    expect(rename).toHaveBeenCalledWith("session", "New title");
    expect(refresh).toHaveBeenCalledWith({ queryKey: ["sessions"] });
  });
  it("preserves rejected names for retry and cancels without changing the conversation", async () => {
    const rename = vi
      .spyOn(api, "renameSession")
      .mockRejectedValue(new Error("A session with that name exists."));
    title();
    fireEvent.change(screen.getByRole("textbox"), { target: { value: "Duplicate title" } });
    fireEvent.click(screen.getByRole("button", { name: "Save conversation title" }));
    expect((await screen.findByRole("alert")).textContent).toContain("name exists");
    expect((screen.getByRole("textbox") as HTMLInputElement).value).toBe("Duplicate title");
    fireEvent.click(screen.getByRole("button", { name: "Cancel title editing" }));
    expect(screen.getByRole("heading").textContent).toBe("Original title");
    expect(rename).toHaveBeenCalledOnce();
    expect(screen.queryByRole("alert")).toBeNull();
  });
});
