import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { fireEvent, render, screen, waitFor } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { beforeEach, describe, expect, it, vi } from "vitest";
import { api } from "@/lib/api";
import { AuthScreen } from "./auth-screen";

vi.mock("@/lib/api", () => ({
  api: { health: vi.fn(), install: vi.fn(), signup: vi.fn(), login: vi.fn() },
}));

beforeEach(() => {
  vi.clearAllMocks();
  vi.mocked(api.health).mockResolvedValue({ status: "ok", setup_required: true, ts: 0 });
});

async function setup() {
  const client = new QueryClient({ defaultOptions: { queries: { retry: false, gcTime: 0 } } });
  render(
    <QueryClientProvider client={client}>
      <AuthScreen />
    </QueryClientProvider>,
  );
  await screen.findByRole("button", { name: "Create operator account" });
  return userEvent.setup();
}

describe("account setup validation", () => {
  it("explains the username rule before sending an installation request", async () => {
    const user = await setup();
    await user.type(screen.getByLabelText("Username", { exact: false }), "ab");
    await user.type(
      screen.getByLabelText("Password", { exact: false, selector: "#auth-password" }),
      "fixture-password",
    );
    await user.type(screen.getByLabelText("Confirm password"), "fixture-password");
    await user.click(screen.getByRole("button", { name: "Create operator account" }));
    expect(screen.getByRole("alert").textContent).toContain("Username must be 3–63");
    expect(api.install).not.toHaveBeenCalled();
    expect((screen.getByLabelText("Username", { exact: false }) as HTMLInputElement).value).toBe(
      "ab",
    );
  });

  it("explains a short password and keeps the current form", async () => {
    const user = await setup();
    await user.type(screen.getByLabelText("Username", { exact: false }), "operator");
    await user.type(
      screen.getByLabelText("Password", { exact: false, selector: "#auth-password" }),
      "short",
    );
    await user.type(screen.getByLabelText("Confirm password"), "short");
    await user.click(screen.getByRole("button", { name: "Create operator account" }));
    expect(screen.getByRole("alert").textContent).toContain("Password is too short");
    expect(api.install).not.toHaveBeenCalled();
    expect((screen.getByLabelText("Confirm password") as HTMLInputElement).value).toBe("short");
  });
});

it("requires an invitation for registration and submits it to the server", async () => {
  vi.mocked(api.health).mockResolvedValue({
    status: "ok",
    setup_required: false,
    signup_enabled: true,
    ts: 0,
  });
  vi.mocked(api.signup).mockResolvedValue({ user_id: "user", username: "invited", role: "user" });
  vi.mocked(api.login).mockResolvedValue({
    user_id: "user",
    username: "invited",
    role: "user",
    token: "fixture",
    expires_at: 1,
  });
  render(
    <QueryClientProvider client={new QueryClient()}>
      <AuthScreen />
    </QueryClientProvider>,
  );
  const user = userEvent.setup();
  await user.click(await screen.findByRole("button", { name: "Sign up" }));
  await user.type(screen.getByLabelText("Username", { exact: false }), "invited");
  await user.type(
    screen.getByLabelText("Password", { exact: false, selector: "#auth-password" }),
    "fixture-password",
  );
  await user.type(screen.getByLabelText("Confirm password"), "fixture-password");
  const button = screen.getByRole("button", { name: "Create account" });
  const form = button.closest("form");
  if (!form) throw new Error("Registration form missing");
  fireEvent.submit(form);
  expect(api.signup).not.toHaveBeenCalled();
  expect(screen.getByRole("alert").textContent).toContain("invitation code is required");
  const code = `inv_${"a".repeat(32)}`;
  await user.type(screen.getByLabelText("Invitation code"), code);
  await user.click(button);
  await waitFor(() => expect(api.signup).toHaveBeenCalledWith("invited", "fixture-password", code));
});
