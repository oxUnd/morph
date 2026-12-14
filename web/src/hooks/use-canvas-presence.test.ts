import { renderHook } from "@testing-library/react";
import { afterEach, expect, it, vi } from "vitest";
import { ApiError, api } from "@/lib/api";
import { useCanvasPresence } from "./use-canvas-presence";

const query = vi.hoisted(() => vi.fn(() => ({})));
vi.mock("@tanstack/react-query", () => ({ useQuery: query }));
vi.mock("@/lib/auth", () => ({ getAuthSnapshot: () => ({ username: "myself" }) }));

it("hides older tabs and displays only the latest cursor per collaborator", () => {
  const peer = { author: "other", value: { username: "peer" }, updated_at: 2, id: "fresh" };
  query.mockReturnValueOnce({
    data: {
      items: [
        peer,
        { ...peer, id: "old", updated_at: 1 },
        { author: "me", value: { username: "myself" }, id: "prior" },
      ],
    },
  });
  vi.spyOn(api, "putCanvasResource").mockRejectedValue(new ApiError(403, "denied"));
  const { result, unmount } = renderHook(() => useCanvasPresence("session", true, []));
  expect(result.current.peers).toEqual([peer]);
  unmount();
});

afterEach(() => {
  vi.restoreAllMocks();
  vi.useRealTimers();
});

it.each(["0", "live"])(
  "refreshes a conflicting presence revision to %s on the next heartbeat",
  async (revision) => {
    vi.useFakeTimers();
    const item = {
      id: "id",
      session_id: "session",
      author: "qa",
      value: {},
      updated_at: 1,
      revision: "first",
    };
    const put = vi
      .spyOn(api, "putCanvasResource")
      .mockResolvedValue(item)
      .mockResolvedValueOnce(item)
      .mockRejectedValueOnce(new ApiError(409, "stale"));
    const lookup = vi.spyOn(api, "canvasResource");
    if (revision === "0") lookup.mockRejectedValue(new ApiError(404, "expired"));
    else lookup.mockResolvedValue({ ...item, revision });
    const remove = vi.spyOn(api, "removeCanvasResource").mockResolvedValue(undefined);
    const { unmount } = renderHook(() => useCanvasPresence("session", true, []));
    await vi.advanceTimersByTimeAsync(3000);
    expect(put.mock.calls.map((call) => call[3])).toEqual(["0", "first", revision]);
    expect(lookup).toHaveBeenCalledTimes(1);
    unmount();
    expect(remove).toHaveBeenCalledTimes(1);
    await vi.advanceTimersByTimeAsync(3000);
    expect(put).toHaveBeenCalledTimes(3);
  },
);
