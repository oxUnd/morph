import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { cleanup, fireEvent, render, screen, waitFor, within } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { afterEach, beforeEach, expect, it, vi } from "vitest";
import { useCurrentUser } from "@/hooks/use-current-user";
import { api } from "@/lib/api";
import { presetRange, utcDate } from "@/lib/usage-dates";
import { AdminPage } from "./admin-page";

vi.mock("@/hooks/use-current-user", () => ({ useCurrentUser: vi.fn() }));
vi.mock("@tanstack/react-router", () => ({
  Link: ({ children }: { children: React.ReactNode }) => <a href="/">{children}</a>,
}));
vi.mock("@/lib/api", () => ({
  api: {
    adminUsers: vi.fn(),
    adminUsage: vi.fn(),
    updateUser: vi.fn(),
    invitations: vi.fn(),
    createInvitations: vi.fn(),
    setInvitationEnabled: vi.fn(),
    invitationUses: vi.fn(),
  },
  errorMessage: (error: unknown) => (error instanceof Error ? error.message : String(error)),
}));
const page = {
  limit: 50,
  offset: 0,
  has_more: false,
  daily: [],
  activity: [],
  year: new Date().getUTCFullYear(),
  timezone: "UTC" as const,
};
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
  vi.mocked(api.adminUsage).mockResolvedValue({
    ...page,
    items: [],
    totals: { input_tokens: "0", output_tokens: "0", total_tokens: "0" },
    user_count: 0,
    unavailable_users: 0,
    complete: true,
    as_of: 1,
  });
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
  expect(api.adminUsage).not.toHaveBeenCalled();
  expect(api.invitations).not.toHaveBeenCalled();
});

it("shows precise global totals and separate per-user token counts by default", async () => {
  const counts = {
    input_tokens: "9007199254740993",
    output_tokens: "17",
    total_tokens: "9007199254741010",
  };
  vi.mocked(api.adminUsage).mockResolvedValue({
    ...page,
    totals: counts,
    user_count: 2,
    unavailable_users: 0,
    complete: true,
    as_of: 1,
    items: [
      { user_id: "member", username: "member", role: "user", disabled: true, usage: counts },
      {
        user_id: "new",
        username: "new-user",
        role: "user",
        disabled: false,
        usage: { input_tokens: "0", output_tokens: "0", total_tokens: "0" },
      },
    ],
  });
  show();
  const table = await screen.findByRole("table");
  expect(within(table).getByText(BigInt(counts.input_tokens).toLocaleString())).toBeTruthy();
  expect(within(table).getByText(BigInt(counts.total_tokens).toLocaleString())).toBeTruthy();
  expect(within(table).getByText("User · Disabled")).toBeTruthy();
  expect(within(table).getAllByText("0")).toHaveLength(3);
  expect(screen.getByRole("button", { name: "Usage" }).getAttribute("aria-pressed")).toBe("true");
});

it("preserves global totals while paging through users", async () => {
  const counts = { input_tokens: "200", output_tokens: "50", total_tokens: "250" };
  vi.mocked(api.adminUsage).mockImplementation(async (offset = 0) => ({
    ...page,
    offset,
    limit: 1,
    has_more: offset === 0,
    totals: counts,
    user_count: 2,
    unavailable_users: 0,
    complete: true,
    as_of: 1,
    items: [
      {
        user_id: String(offset),
        username: offset ? "second-user" : "first-user",
        role: "user",
        disabled: false,
        usage: counts,
      },
    ],
  }));
  show();
  await screen.findByText("first-user");
  fireEvent.click(screen.getByRole("button", { name: "Next users" }));
  await screen.findByText("second-user");
  expect(api.adminUsage).toHaveBeenLastCalledWith(
    1,
    expect.objectContaining({ year: new Date().getUTCFullYear() }),
  );
  expect(screen.queryByText("first-user")).toBeNull();
  expect(screen.getAllByText("250")).toHaveLength(2);
});

it("marks unavailable usage and partial totals instead of displaying zero", async () => {
  vi.mocked(api.adminUsage).mockResolvedValue({
    ...page,
    totals: { input_tokens: "100", output_tokens: "20", total_tokens: "120" },
    user_count: 1,
    unavailable_users: 1,
    complete: false,
    as_of: 1,
    items: [{ user_id: "member", username: "member", role: "user", disabled: false, usage: null }],
  });
  show();
  expect((await screen.findByRole("alert")).textContent).toContain(
    "Totals include readable accounts only",
  );
  expect(screen.getByText("Usage unavailable")).toBeTruthy();
  expect(screen.getByText("Total tokens · partial")).toBeTruthy();
  expect(screen.queryByText("0")).toBeNull();
});

it("reports usage errors and allows a manual refresh", async () => {
  vi.mocked(api.adminUsage).mockRejectedValueOnce(new Error("Temporarily unavailable"));
  show();
  expect((await screen.findByRole("alert")).textContent).toContain("Temporarily unavailable");
  fireEvent.click(screen.getByRole("button", { name: "Refresh usage" }));
  await waitFor(() => expect(screen.queryByRole("alert")).toBeNull());
  expect(api.adminUsage).toHaveBeenCalledTimes(2);
});

it("applies date presets and rejects reversed date ranges before querying", async () => {
  show();
  await screen.findByRole("table");
  fireEvent.change(screen.getByRole("combobox", { name: "Date range" }), {
    target: { value: "7" },
  });
  await waitFor(() =>
    expect(api.adminUsage).toHaveBeenLastCalledWith(0, expect.objectContaining(presetRange("7"))),
  );
  fireEvent.change(screen.getByLabelText("From (UTC)"), { target: { value: "2024-03-02" } });
  fireEvent.change(screen.getByLabelText("To (UTC)"), { target: { value: "2024-03-01" } });
  const requests = vi.mocked(api.adminUsage).mock.calls.length;
  fireEvent.click(screen.getByRole("button", { name: "Apply dates" }));
  expect(screen.getByRole("alert").textContent).toContain("valid range");
  expect(api.adminUsage).toHaveBeenCalledTimes(requests);
});

it("filters summary and user rows when a heatmap day is selected", async () => {
  const today = utcDate(new Date());
  const counts = { input_tokens: "10", output_tokens: "2", total_tokens: "12" };
  vi.mocked(api.adminUsage).mockResolvedValue({
    ...page,
    totals: counts,
    user_count: 0,
    unavailable_users: 0,
    complete: true,
    as_of: 1,
    items: [],
    daily: [{ date: today, usage: counts }],
    activity: [{ date: today, usage: counts }],
  });
  show();
  fireEvent.click(await screen.findByRole("button", { name: `${today}: 12 tokens` }));
  await waitFor(() =>
    expect(api.adminUsage).toHaveBeenLastCalledWith(0, {
      from: today,
      to: today,
      year: Number(today.slice(0, 4)),
    }),
  );
  expect((screen.getByLabelText("From (UTC)") as HTMLInputElement).value).toBe(today);
  expect((screen.getByLabelText("To (UTC)") as HTMLInputElement).value).toBe(today);
});

it("saves a reviewed role and account status change", async () => {
  vi.mocked(api.updateUser).mockResolvedValue(undefined);
  show();
  fireEvent.click(screen.getByRole("button", { name: "Users" }));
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
