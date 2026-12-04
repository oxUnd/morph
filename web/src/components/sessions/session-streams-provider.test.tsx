import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { fireEvent, render, screen } from "@testing-library/react";
import { StrictMode } from "react";
import { afterEach, expect, it, vi } from "vitest";
import { useSessionStream } from "@/hooks/use-session-stream";
import { SessionStreamsProvider } from "./session-streams-provider";

vi.mock("@/lib/auth", () => ({ authHeaders: () => ({}), clearAuth: vi.fn() }));
afterEach(() => vi.unstubAllGlobals());
function Session({ id }: { id: string }) {
  const { draft, setDraft } = useSessionStream(id);
  return (
    <input aria-label="Draft" value={draft} onChange={(event) => setDraft(event.target.value)} />
  );
}
it("keeps drafts by session through route changes under StrictMode", () => {
  vi.stubGlobal(
    "fetch",
    vi.fn(
      (_url, init: RequestInit) =>
        new Promise((_resolve, reject) => {
          init.signal?.addEventListener("abort", () =>
            reject(new DOMException("Aborted", "AbortError")),
          );
        }),
    ),
  );
  const client = new QueryClient();
  const app = (id: string) => (
    <StrictMode>
      <QueryClientProvider client={client}>
        <SessionStreamsProvider>
          <Session key={id} id={id} />
        </SessionStreamsProvider>
      </QueryClientProvider>
    </StrictMode>
  );
  const view = render(app("one"));
  fireEvent.change(screen.getByRole("textbox", { name: "Draft" }), {
    target: { value: "First draft" },
  });
  view.rerender(app("two"));
  expect((screen.getByRole("textbox") as HTMLInputElement).value).toBe("");
  fireEvent.change(screen.getByRole("textbox"), { target: { value: "Second draft" } });
  view.rerender(app("one"));
  expect((screen.getByRole("textbox") as HTMLInputElement).value).toBe("First draft");
  view.unmount();
  client.clear();
});
