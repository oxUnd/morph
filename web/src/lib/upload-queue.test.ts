import { File as NodeFile } from "node:buffer";
import { createHash, webcrypto } from "node:crypto";
import { afterEach, beforeEach, expect, it, vi } from "vitest";
import { ApiError, api } from "./api";
import { clearAuth, setAuth } from "./auth";
import type { ManagedFile, UploadStatus } from "./files";
import { SessionStreams } from "./session-streams";
import {
  assetLimit,
  chunkSize,
  rawUploadLimit,
  resumable,
  savedUploads,
  UploadCancelled,
  UploadQueue,
  videoLimit,
} from "./upload-queue";

const target = { root: "workspace" as const, path: "" };
const clip = (data: Uint8Array<ArrayBuffer>) =>
  new NodeFile([data], "video.mp4", { type: "video/mp4" }) as unknown as File;
const sha = (data: Uint8Array | string) => createHash("sha256").update(data).digest("hex");
const file: ManagedFile = {
  ...target,
  path: "video_1.mp4",
  name: "video_1.mp4",
  type: "file",
  mime: "video/mp4",
  size_bytes: 3,
  modified_at: 0,
};
const empty = { ...target, name: "video.mp4", size: 3, offset: 0, prefix: "" };
const complete = { ...empty, offset: 3, done: true, final_name: file.name };
let queue: UploadQueue;
beforeEach(() => {
  vi.stubGlobal("crypto", webcrypto);
  queue = new UploadQueue();
  setAuth("test", "owner");
});
afterEach(() => {
  queue.forget();
  clearAuth();
  localStorage.clear();
  vi.restoreAllMocks();
  vi.unstubAllGlobals();
});

it("routes all original videos and multi-chunk assets through the resumable protocol", () => {
  const movie = clip(new Uint8Array(3));
  expect(resumable(movie)).toBe(true);
  expect(assetLimit(movie)).toBe(videoLimit);
  const doc = new File([], "file.pdf");
  expect(resumable(doc)).toBe(false);
  Object.defineProperty(doc, "size", { value: chunkSize });
  expect(resumable(doc)).toBe(true);
  expect(assetLimit(doc)).toBe(rawUploadLimit);
});

it("recovers a Chat video only after verifying the original prefix and sends the missing tail", async () => {
  const bytes = new Uint8Array(chunkSize + 3);
  bytes.set([1, 2, 3], chunkSize);
  const source = clip(bytes);
  const prefix = sha(sha(bytes.subarray(0, chunkSize)));
  const partial = { ...empty, size: source.size, offset: chunkSize, prefix };
  const id = "a".repeat(32);
  const begin = vi.spyOn(api, "beginUpload").mockResolvedValue(partial);
  const chunk = vi
    .spyOn(api, "uploadChunk")
    .mockResolvedValueOnce({
      ...partial,
      offset: source.size,
      prefix: sha(prefix + sha(bytes.subarray(chunkSize))),
    })
    .mockResolvedValueOnce({ ...complete, size: source.size, offset: source.size });
  vi.spyOn(api, "fileMeta").mockResolvedValue({ ...file, size_bytes: source.size });
  const transfer = queue.restore("original", id, "chat", partial);
  expect(savedUploads("original").get(id)).toBe("chat");
  expect(savedUploads("other").size).toBe(0);
  setAuth("other", "someone");
  expect(savedUploads("original").size).toBe(0);
  setAuth("test", "owner");
  queue.resume(id, clip(new Uint8Array(3)));
  expect(begin).not.toHaveBeenCalled();
  const invalid = bytes.slice();
  invalid[1] = 5;
  queue.resume(id, clip(invalid));
  await vi.waitFor(() =>
    expect(queue.getSnapshot()[0]).toMatchObject({ phase: "reselect", error: expect.any(String) }),
  );
  expect(chunk).not.toHaveBeenCalled();
  queue.resume(id, source);
  await expect(transfer).resolves.toMatchObject({ asset: { path: file.path } });
  expect(chunk).toHaveBeenCalledTimes(2);
  expect(chunk.mock.calls[0][2]).toBe(
    `offset=${chunkSize}&sha256=${sha(bytes.subarray(chunkSize))}`,
  );
  expect(chunk.mock.calls[0][3]?.byteLength).toBe(3);
  expect(api.fileMeta).toHaveBeenCalledWith(
    "original",
    { ...target, path: file.path },
    expect.any(AbortSignal),
  );
  expect(savedUploads("original").size).toBe(0);
});

it("finishes a Files transfer while Canvas is paused and retries metadata without publishing twice", async () => {
  const begin = vi
    .spyOn(api, "beginUpload")
    .mockResolvedValueOnce(empty)
    .mockResolvedValueOnce({ ...empty, size: 0 })
    .mockResolvedValueOnce(complete);
  const chunk = vi
    .spyOn(api, "uploadChunk")
    .mockResolvedValueOnce({ ...complete, size: 0, offset: 0 });
  vi.spyOn(api, "fileMeta")
    .mockRejectedValueOnce(new ApiError(400, "metadata unavailable"))
    .mockResolvedValueOnce(file);
  const canvas = queue.asset("board", "canvas", clip(new Uint8Array(3)));
  const id = queue.getSnapshot()[0].id;
  queue.pause(id);
  await queue.enqueue("files", "files", new File([], "empty"), target);
  expect(queue.getSnapshot().map((job) => job.phase)).toEqual(["paused", "complete"]);
  queue.resume(id);
  await vi.waitFor(() => expect(queue.getSnapshot()[0].error).toContain("metadata unavailable"));
  queue.resume(id);
  await expect(canvas).resolves.toEqual(file);
  expect(begin).toHaveBeenCalledTimes(3);
  expect(chunk).toHaveBeenCalledTimes(1);
});

it("cancels one Chat upload, releases its slot and keeps the rest of the same draft batch", async () => {
  const registry = new SessionStreams(vi.fn());
  const stream = registry.get("chat");
  vi.spyOn(api, "beginUpload").mockResolvedValue(empty);
  const chunk = vi.spyOn(api, "uploadChunk").mockResolvedValue(empty);
  vi.spyOn(api, "uploadFile").mockResolvedValue(file);
  const batch = stream.upload([clip(new Uint8Array(3)), new File([], "next.txt")]);
  const id = registry.uploads.getSnapshot()[0].id;
  await registry.uploads.cancel(id);
  await batch;
  expect(chunk).toHaveBeenCalledWith("chat", id, "cancel=1");
  expect(stream.getSnapshot()).toMatchObject({ uploading: 0, files: [{ file }] });
  expect(registry.uploads.getSnapshot()).toEqual([]);
  registry.dispose();
});

it("keeps the saved route on disposal and discards only explicitly cancelled server jobs", async () => {
  const id = "b".repeat(32);
  const status: UploadStatus = { ...empty, offset: 0 };
  const cancel = vi.spyOn(api, "uploadChunk").mockResolvedValue(status);
  const first = queue.restore("ctx", id, "canvas", status);
  queue.forget();
  await expect(first).rejects.toBeInstanceOf(UploadCancelled);
  expect(cancel).not.toHaveBeenCalled();
  expect(savedUploads("ctx").get(id)).toBe("canvas");
  queue = new UploadQueue();
  const next = queue.restore("ctx", id, "canvas", status);
  await queue.cancel(id);
  await expect(next).rejects.toBeInstanceOf(UploadCancelled);
  expect(cancel).toHaveBeenCalledWith("ctx", id, "cancel=1");
  expect(savedUploads("ctx").size).toBe(0);
});
