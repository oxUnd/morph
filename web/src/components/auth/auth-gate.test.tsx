import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { act, cleanup, fireEvent, render, screen } from "@testing-library/react";
import { afterEach, describe, expect, it, vi } from "vitest";
import { useCurrentUser } from "@/hooks/use-current-user";
import { ApiError, api } from "@/lib/api";
import { AuthGate } from "./auth-gate";

vi.mock("@/lib/auth", () => ({
  useAuth: () => ({ token: "test-token", username: "tester" }),
  clearAuth: vi.fn(),
}));
vi.mock("./auth-screen", () => ({ AuthScreen: () => <p>Sign in</p> }));

const user = { user_id: "tester", username: "tester", role: "user" as const };

afterEach(() => {
  cleanup();
  vi.restoreAllMocks();
});

function VerificationProbe() {
  const query = useCurrentUser();
  return <output>{query.status}</output>;
}

function mount() {
  const client = new QueryClient();
  const view = render(
    <QueryClientProvider client={client}>
      <AuthGate>
        <textarea aria-label="Draft" />
      </AuthGate>
      <VerificationProbe />
    </QueryClientProvider>,
  );
  return { client, ...view };
}

describe("background account verification", () => {
  it.each([new TypeError("Network unavailable"), new ApiError(503, "Unavailable")])(
    "preserves the conversation and draft on transient failure: %s",
    async (failure) => {
      const verify = vi.spyOn(api, "me").mockResolvedValue(user);
      const { client, unmount } = mount();
      const input = await screen.findByRole("textbox", { name: "Draft" });
      input.focus();
      fireEvent.change(input, { target: { value: "Keep my draft" } });
      verify.mockRejectedValue(failure);
      await act(async () => {
        await client.refetchQueries({ queryKey: ["me", "tester"] });
      });
      await screen.findByText("error");
      expect(screen.getByRole("textbox", { name: "Draft" })).toBe(input);
      expect((input as HTMLTextAreaElement).value).toBe("Keep my draft");
      expect(document.activeElement).toBe(input);
      verify.mockResolvedValue(user);
      await act(async () => {
        await client.refetchQueries({ queryKey: ["me", "tester"] });
      });
      await screen.findByText("success");
      expect(screen.getByRole("textbox", { name: "Draft" })).toBe(input);
      unmount();
      client.clear();
    },
  );

  it.each([401, 403])("blocks the app when access is rejected (%s)", async (status) => {
    const verify = vi.spyOn(api, "me").mockResolvedValue(user);
    const { client, unmount } = mount();
    await screen.findByRole("textbox", { name: "Draft" });
    verify.mockRejectedValue(new ApiError(status, "Access rejected"));
    await act(async () => {
      await client.refetchQueries({ queryKey: ["me", "tester"] });
    });
    await screen.findByRole("alert");
    expect(screen.queryByRole("textbox", { name: "Draft" })).toBeNull();
    expect(screen.getByRole("alert").textContent).toBe("Could not verify your account.");
    unmount();
    client.clear();
  });

  it("requires successful verification before first entry", async () => {
    vi.spyOn(api, "me").mockRejectedValue(new ApiError(503, "Unavailable"));
    const { client, unmount } = mount();
    await screen.findByRole("alert");
    expect(screen.queryByRole("textbox", { name: "Draft" })).toBeNull();
    unmount();
    client.clear();
  });
});
