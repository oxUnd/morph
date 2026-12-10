import { afterEach, describe, expect, it, vi } from "vitest";
import { MediaImageQueue, type MediaImageRequest } from "./media-image";

afterEach(() => vi.useRealTimers());

function setup() {
  const workers: {
    postMessage: ReturnType<typeof vi.fn>;
    terminate: ReturnType<typeof vi.fn>;
    onmessage?: Worker["onmessage"];
    onerror?: Worker["onerror"];
  }[] = [];
  const queue = new MediaImageQueue(() => {
    const worker = { postMessage: vi.fn(), terminate: vi.fn() };
    workers.push(worker);
    return worker as unknown as Worker;
  });
  return { queue, workers };
}
const request: MediaImageRequest = {
  kind: "heif",
  url: "/original.heic",
  mime: "image/heic",
  bytes: 100,
  size: 256,
  headers: {},
};

describe("media preview workers", () => {
  it("limits HEIC decoding to one worker, lets audio proceed, and releases workers after completion", async () => {
    const { queue, workers } = setup();
    const first = queue.decode(request, new AbortController().signal);
    const second = queue.decode(request, new AbortController().signal);
    const audio = queue.decode({ ...request, kind: "audio" }, new AbortController().signal);
    expect(workers).toHaveLength(2);
    const blob = new Blob(["jpeg"]);
    workers[0]?.onmessage?.call(
      null as unknown as Worker,
      new MessageEvent("message", { data: { blob } }),
    );
    expect(await first).toBe(blob);
    expect(workers).toHaveLength(3);
    expect(workers[0]?.terminate).toHaveBeenCalled();
    workers[1]?.onmessage?.call(
      null as unknown as Worker,
      new MessageEvent("message", { data: { blob: null } }),
    );
    workers[2]?.onmessage?.call(
      null as unknown as Worker,
      new MessageEvent("message", { data: { blob } }),
    );
    expect(await audio).toBeNull();
    expect(await second).toBe(blob);
  });

  it("cancels active and queued work without leaving worker slots occupied", async () => {
    const { queue, workers } = setup();
    const running = new AbortController();
    const queued = new AbortController();
    const first = queue.decode(request, running.signal);
    const second = queue.decode(request, queued.signal);
    const rejectedFirst = expect(first).rejects.toMatchObject({ name: "AbortError" });
    const rejectedSecond = expect(second).rejects.toMatchObject({ name: "AbortError" });
    queued.abort();
    running.abort();
    await Promise.all([rejectedFirst, rejectedSecond]);
    expect(workers).toHaveLength(1);
    expect(workers[0]?.terminate).toHaveBeenCalled();
    const next = queue.decode(request, new AbortController().signal);
    workers[1]?.onmessage?.call(
      null as unknown as Worker,
      new MessageEvent("message", { data: { blob: null } }),
    );
    await next;
  });

  it("terminates unresponsive decoding and permits a later request", async () => {
    vi.useFakeTimers();
    const { queue, workers } = setup();
    const slow = queue.decode(request, new AbortController().signal);
    const rejected = expect(slow).rejects.toThrow("timed out");
    await vi.advanceTimersByTimeAsync(30_000);
    await rejected;
    expect(workers[0]?.terminate).toHaveBeenCalled();
    const next = queue.decode(request, new AbortController().signal);
    workers[1]?.onmessage?.call(
      null as unknown as Worker,
      new MessageEvent("message", { data: { blob: null } }),
    );
    await next;
  });
});
