import { afterEach, expect, it, vi } from "vitest";
import type { ArtifactData, SessionMessage } from "@/types/api";
import { ApiError, api } from "./api";
import type { ManagedFile } from "./files";
import { listSessionFiles, sessionFileReferences } from "./session-files";

afterEach(() => vi.restoreAllMocks());

function message(id: number, role: string, content: string): SessionMessage {
  return { id, role, content, turn_id: "turn", token_count: 0, compressed: 0, created_at: 1 };
}

const artifact: ArtifactData = {
  id: "art_image",
  kind: "image",
  mime: "image/png",
  filename: "image.png",
  url: "/api/artifacts/art_image",
  size_bytes: 1024,
  turn_id: "turn",
};
const image: ManagedFile = {
  root: "output",
  path: "image.png",
  name: "image.png",
  type: "file",
  mime: "image/png",
  size_bytes: 1024,
  modified_at: 1,
};

it("collects registered outputs, attachments, local reply links and explicit tool artifacts", () => {
  const messages = [
    message(
      1,
      "user",
      "Read this\n\nAttached files:\n- [input](morph-file://workspace/uploads/input.pdf)",
    ),
    message(
      2,
      "assistant",
      "[image](/api/artifacts/art_image) [report](reports/result.html) [web](https://example.com)",
    ),
    message(3, "tool", JSON.stringify({ artifacts: [{ path: "/workspace/result.csv" }] })),
    {
      ...message(4, "tool", "Truncated tool output"),
      payload_json: JSON.stringify({ artifacts: [{ path: "/workspace/retained.pdf" }] }),
    },
  ];
  expect(sessionFileReferences(messages, [artifact])).toEqual([
    { path: "", artifact: "art_image" },
    { root: "workspace", path: "uploads/input.pdf" },
    { path: "reports/result.html" },
    { path: "/workspace/result.csv" },
    { path: "/workspace/retained.pdf" },
  ]);
});

it("loads earlier history, resolves aliases, and omits missing files and directories", async () => {
  const artifacts = vi
    .spyOn(api, "listArtifacts")
    .mockResolvedValue({ items: [artifact], offset: 0, limit: 50, has_more: false });
  const messages = vi
    .spyOn(api, "listFileMessages")
    .mockResolvedValueOnce({
      items: [message(20, "assistant", "[same](morph-file://output/image.png)")],
      has_more: true,
      limit: 100,
      next_before_sequence: 20,
    })
    .mockResolvedValueOnce({
      items: [message(1, "user", "[old](old.pdf) [gone](gone.pdf) [folder](folder/)")],
      has_more: false,
      limit: 100,
    });
  vi.spyOn(api, "fileMeta").mockImplementation(async (_session, reference) => {
    if (reference.artifact || reference.path === "image.png") return image;
    if (reference.path === "gone.pdf") throw new ApiError(404, "missing");
    return {
      ...image,
      root: "workspace",
      path: reference.path,
      name: reference.path,
      type: reference.path === "folder" ? "directory" : "file",
    };
  });
  const signal = new AbortController().signal;
  const first = await listSessionFiles("only-this-session", undefined, signal);
  expect(first.items.map((file) => file.path)).toEqual(["image.png"]);
  expect(messages).toHaveBeenCalledTimes(1);
  const second = await listSessionFiles(
    "only-this-session",
    undefined,
    signal,
    first.next ?? undefined,
  );
  expect(artifacts).toHaveBeenCalledWith("only-this-session", 0, signal);
  expect(messages).toHaveBeenNthCalledWith(2, "only-this-session", 20, signal);
  expect(second.items.map((file) => file.path)).toEqual(["old.pdf"]);
  expect(second.next).toBeNull();
  expect(api.fileMeta).toHaveBeenCalledTimes(5);
});

it("reports backend failures instead of showing an incomplete successful list", async () => {
  vi.spyOn(api, "listArtifacts").mockResolvedValue({
    items: [artifact],
    offset: 0,
    limit: 50,
    has_more: false,
  });
  vi.spyOn(api, "listFileMessages").mockResolvedValue({ items: [], has_more: false, limit: 50 });
  vi.spyOn(api, "fileMeta").mockRejectedValue(new ApiError(500, "metadata unavailable"));
  await expect(listSessionFiles("s", undefined, new AbortController().signal)).rejects.toThrow(
    "metadata unavailable",
  );
});

it("stops a broken history cursor instead of repeatedly requesting the same page", async () => {
  vi.spyOn(api, "listArtifacts").mockResolvedValue({
    items: [],
    offset: 0,
    limit: 50,
    has_more: false,
  });
  const messages = vi.spyOn(api, "listFileMessages").mockResolvedValue({
    items: [],
    has_more: true,
    limit: 100,
    next_before_sequence: 20,
  });
  const signal = new AbortController().signal;
  const first = await listSessionFiles("s", undefined, signal);
  await expect(listSessionFiles("s", undefined, signal, first.next ?? undefined)).rejects.toThrow(
    "earlier conversation files",
  );
  expect(messages).toHaveBeenCalledTimes(2);
});

it("resolves only one bounded batch from a message with many links", async () => {
  const artifacts = vi
    .spyOn(api, "listArtifacts")
    .mockResolvedValue({ items: [], offset: 0, limit: 50, has_more: false });
  const messages = vi.spyOn(api, "listFileMessages").mockResolvedValue({
    items: [
      message(
        1,
        "assistant",
        Array.from({ length: 120 }, (_, index) => `[file](file-${index}.txt)`).join("\n"),
      ),
    ],
    has_more: false,
    limit: 50,
  });
  let active = 0;
  let maximum = 0;
  const meta = vi.spyOn(api, "fileMeta").mockImplementation(async (_session, reference) => {
    active++;
    maximum = Math.max(maximum, active);
    await Promise.resolve();
    active--;
    return { ...image, path: reference.path, name: reference.path };
  });
  const signal = new AbortController().signal;
  const first = await listSessionFiles("s", undefined, signal);
  expect(first.items).toHaveLength(50);
  expect(meta).toHaveBeenCalledTimes(50);
  expect(maximum).toBeLessThanOrEqual(6);
  const second = await listSessionFiles("s", undefined, signal, first.next ?? undefined);
  expect(second.items).toHaveLength(50);
  expect(meta).toHaveBeenCalledTimes(100);
  expect(messages).toHaveBeenCalledTimes(1);
  expect(artifacts).toHaveBeenCalledTimes(1);
});
