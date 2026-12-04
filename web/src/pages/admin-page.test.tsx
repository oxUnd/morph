import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { cleanup, fireEvent, render, screen, waitFor } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { afterEach, beforeEach, expect, it, vi } from "vitest";
import { useCurrentUser } from "@/hooks/use-current-user";
import { api } from "@/lib/api";
import { AdminPage } from "./admin-page";

vi.mock("@/hooks/use-current-user", () => ({ useCurrentUser: vi.fn() }));
vi.mock("@tanstack/react-router", () => ({
  Link: ({ children }: { children: React.ReactNode }) => <a href="/">{children}</a>,
}));
vi.mock("@/lib/api", () => ({
  api: {
    adminUsers: vi.fn(),
    updateUser: vi.fn(),
    invitations: vi.fn(),
    createInvitations: vi.fn(),
    setInvitationEnabled: vi.fn(),
    invitationUses: vi.fn(),
  },
  errorMessage: (error: unknown) => (error instanceof Error ? error.message : String(error)),
}));
const page = { limit: 50, offset: 0, has_more: false };
beforeEach(() => {
  vi.clearAllMocks();
  vi.mocked(useCurrentUser).mockReturnValue({
    data: { user_id: "admin", username: "operator", role: "admin" },
    isPending: false,
    isError: false,
  } as ReturnType<typeof useCurrentUser>);
  vi.mocked(api.adminUsers).mockResolvedValue({
    ...page,
    items: [
      {
        user_id: "member",
        username: "member",
        role: "user",
        disabled: false,
        created_at: 1,
        updated_at: 1,
      },
    ],
  });
  vi.mocked(api.invitations).mockResolvedValue({ ...page, items: [] });
});
afterEach(cleanup);
function show() {
  render(
    <QueryClientProvider
      client={new QueryClient({ defaultOptions: { queries: { retry: false, gcTime: 0 } } })}
    >
      <AdminPage />
    </QueryClientProvider>,
  );
}

it("refuses ordinary users without requesting management data", () => {
  vi.mocked(useCurrentUser).mockReturnValue({
    data: { user_id: "member", username: "member", role: "user" },
    isPending: false,
    isError: false,
  } as ReturnType<typeof useCurrentUser>);
  show();
  expect(screen.getByRole("heading", { name: "Administrator access required" })).toBeTruthy();
  expect(api.adminUsers).not.toHaveBeenCalled();
  expect(api.invitations).not.toHaveBeenCalled();
});

it("saves a reviewed role and account status change", async () => {
  vi.mocked(api.updateUser).mockResolvedValue(undefined);
  show();
  const role = await screen.findByLabelText("Role for member");
  fireEvent.change(role, { target: { value: "admin" } });
  fireEvent.change(screen.getByLabelText("Status for member"), { target: { value: "disabled" } });
  fireEvent.click(screen.getByRole("button", { name: "Save" }));
  await waitFor(() =>
    expect(api.updateUser).toHaveBeenCalledWith("member", { role: "admin", disabled: true }),
  );
});

it("generates codes with limits and displays full codes for copying once", async () => {
  const code = `inv_${"a".repeat(32)}`;
  vi.mocked(api.createInvitations).mockResolvedValue({
    items: [
      {
        id: "i",
        code,
        code_hint: "inv_aaaa...",
        label: "test",
        created_by: "admin",
        status: "active",
        enabled: true,
        max_uses: 1,
        uses: 0,
        expires_at: null,
        created_at: 1,
        last_used_at: null,
      },
    ],
  });
  const user = userEvent.setup();
  show();
  await user.click(screen.getByRole("button", { name: "Invitations" }));
  await user.type(screen.getByLabelText("Label"), "test");
  await user.click(screen.getByRole("button", { name: "Generate codes" }));
  expect(await screen.findByRole("textbox", { name: "Generated invitation codes" })).toHaveProperty(
    "value",
    code,
  );
  expect(api.createInvitations).toHaveBeenCalledWith(
    expect.objectContaining({ count: 1, max_uses: 1, label: "test" }),
  );
  await user.click(screen.getByRole("button", { name: "Done" }));
  expect(screen.queryByRole("textbox", { name: "Generated invitation codes" })).toBeNull();
});
