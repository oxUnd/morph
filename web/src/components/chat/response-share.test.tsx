import { act, fireEvent, render, screen, waitFor } from "@testing-library/react";
import { afterEach, beforeEach, expect, it, vi } from "vitest";
import { api } from "@/lib/api";
import { clearAuth, setAuth } from "@/lib/auth";
import { shareUrl } from "@/lib/shares";
import { ResponseShare } from "./response-share";

const saved = { id: `shr_${"a".repeat(64)}`, created_at: 1 };
const props = {
  sessionId: "session",
  responseId: "7.digest",
  content: "![Image](morph-file://output/image.png)",
  onClose: vi.fn(),
};
beforeEach(() => {
  setAuth("owner-token", "alice");
  vi.spyOn(api, "responseShare").mockResolvedValue(null);
  vi.spyOn(api, "createResponseShare").mockResolvedValue(saved);
  vi.spyOn(api, "revokeResponseShare").mockResolvedValue();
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
  clearAuth();
});

it("creates and copies a link, restores it on reopening and revokes it", async () => {
  const view = render(<ResponseShare {...props} />);
  await waitFor(() =>
    expect(
      (screen.getByRole("button", { name: "Create link" }) as HTMLButtonElement).disabled,
    ).toBe(false),
  );
  fireEvent.click(screen.getByRole("button", { name: "Create link" }));
  await screen.findByRole("button", { name: "Copy link" });
  expect(api.createResponseShare).toHaveBeenCalledExactlyOnceWith("session", "7.digest", [
    { root: "output", path: "image.png" },
  ]);
  expect((screen.getByRole("textbox", { name: "Sharing link" }) as HTMLInputElement).value).toBe(
    shareUrl(saved.id),
  );
  fireEvent.click(screen.getByRole("button", { name: "Copy link" }));
  await screen.findByText("Link copied.");
  expect(navigator.clipboard.writeText).toHaveBeenCalledExactlyOnceWith(shareUrl(saved.id));
  view.unmount();
  vi.mocked(api.responseShare).mockResolvedValue(saved);
  render(<ResponseShare {...props} />);
  await screen.findByRole("button", { name: "Copy link" });
  expect(api.createResponseShare).toHaveBeenCalledTimes(1);
  fireEvent.click(screen.getByRole("button", { name: "Revoke link" }));
  await screen.findByText("Link revoked. It can no longer be opened.");
  expect(api.revokeResponseShare).toHaveBeenCalledExactlyOnceWith("session", "7.digest");
  expect(screen.queryByRole("textbox", { name: "Sharing link" })).toBeNull();
});

it("allows a text-only snapshot and preserves the link on clipboard or revocation errors", async () => {
  render(<ResponseShare {...props} />);
  await waitFor(() =>
    expect((screen.getByRole("checkbox") as HTMLInputElement).disabled).toBe(false),
  );
  fireEvent.click(screen.getByRole("checkbox"));
  fireEvent.click(screen.getByRole("button", { name: "Create link" }));
  await screen.findByRole("button", { name: "Copy link" });
  expect(api.createResponseShare).toHaveBeenCalledWith("session", "7.digest", []);
  vi.mocked(navigator.clipboard.writeText).mockRejectedValue(new Error("Denied"));
  fireEvent.click(screen.getByRole("button", { name: "Copy link" }));
  expect((await screen.findByRole("alert")).textContent).toContain("copy it manually");
  vi.mocked(api.revokeResponseShare).mockRejectedValue(new Error("Offline"));
  fireEvent.click(screen.getByRole("button", { name: "Revoke link" }));
  expect((await screen.findByRole("alert")).textContent).toContain("Offline");
  expect(screen.getByRole("textbox", { name: "Sharing link" })).toBeTruthy();
});

it("retries failed lookups and does not publish before a deliberate click", async () => {
  vi.mocked(api.responseShare).mockRejectedValueOnce(new Error("Offline"));
  render(<ResponseShare {...props} />);
  await screen.findByRole("alert");
  expect(api.createResponseShare).not.toHaveBeenCalled();
  fireEvent.click(screen.getByRole("button", { name: "Retry" }));
  await waitFor(() =>
    expect(
      (screen.getByRole("button", { name: "Create link" }) as HTMLButtonElement).disabled,
    ).toBe(false),
  );
  expect(screen.queryByRole("alert")).toBeNull();
  expect(api.createResponseShare).not.toHaveBeenCalled();
});

it("ignores a late lookup after an account change", async () => {
  let finish!: (value: typeof saved) => void;
  vi.mocked(api.responseShare).mockReturnValue(
    new Promise((resolve) => {
      finish = resolve;
    }),
  );
  render(<ResponseShare {...props} />);
  setAuth("other-token", "bob");
  await act(async () => finish(saved));
  expect(screen.queryByRole("textbox", { name: "Sharing link" })).toBeNull();
});
