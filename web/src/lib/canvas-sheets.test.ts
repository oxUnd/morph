import { afterEach, expect, it, vi } from "vitest";
import { api } from "./api";
import type { CanvasFileItem } from "./canvas-creative";
import { createSheet, sheetSources } from "./canvas-sheets";
import { CanvasStore } from "./canvas-store";

vi.mock("./api", () => ({
  api: { listCanvas: vi.fn(), fileContent: vi.fn(), uploadFile: vi.fn() },
  errorMessage: (error: Error) => error.message,
}));
vi.mock("./auth", () => ({
  getToken: () => "owner",
  getAuthSnapshot: () => ({ username: "owner" }),
}));

afterEach(() => {
  vi.clearAllTimers();
  vi.useRealTimers();
  vi.restoreAllMocks();
  vi.unstubAllGlobals();
});

it("splits a PNG into an ordered storyboard, merges its tiles and undoes each operation as a unit", async () => {
  vi.useFakeTimers();
  const source: CanvasFileItem = {
    kind: "file",
    id: "source",
    pinned: true,
    x: 0,
    y: 0,
    width: 280,
    height: 304,
    file: {
      root: "workspace",
      path: "source.png",
      name: "source.png",
      mime: "image/png",
      type: "file",
      size_bytes: 150,
      modified_at: 1,
    },
  };
  vi.mocked(api.listCanvas).mockResolvedValue({ nodes: [], role: "owner" });
  const blob = new Blob(["image"], { type: "image/png" });
  vi.mocked(api.fileContent).mockResolvedValue(blob);
  vi.mocked(api.uploadFile).mockImplementation(async (_session, file) => ({
    ...source.file,
    name: file.name,
    path: file.name,
  }));
  const close = vi.fn();
  vi.stubGlobal("createImageBitmap", async () => ({ width: 1024, height: 1024, close }));
  const drawImage = vi.fn(),
    fillText = vi.fn();
  const sizes: number[][] = [];
  vi.spyOn(HTMLCanvasElement.prototype, "getContext").mockImplementation(function (
    this: HTMLCanvasElement,
  ) {
    return {
      canvas: this,
      drawImage,
      fillText,
      fillRect: vi.fn(),
    } as unknown as CanvasRenderingContext2D;
  });
  vi.spyOn(HTMLCanvasElement.prototype, "toBlob").mockImplementation(function (
    this: HTMLCanvasElement,
    callback,
  ) {
    sizes.push([this.width, this.height]);
    callback(blob);
  });
  const store = new CanvasStore("storyboard");
  await store.load();
  store.edit([source]);
  const board = () => store.getSnapshot().document;
  const id = await createSheet(store, [source], 2, 2, 0, 1, false);
  const frame = board().items.find((item) => item.id === id);
  if (!frame) throw new Error("Missing storyboard");
  expect(frame).toMatchObject({ kind: "frame", columns: 2, arrangement: "storyboard" });
  const tiles = sheetSources(board(), [frame]);
  expect(tiles.map((tile) => tile.file.name.slice(-6))).toEqual([
    "01.png",
    "02.png",
    "03.png",
    "04.png",
  ]);
  expect(sizes).toEqual(Array(4).fill([512, 512]));
  await createSheet(store, tiles, 2, 2, 2048, 1, true);
  expect(sizes[4]).toEqual([2048, 2048]);
  expect(fillText.mock.calls.map((args) => args[0])).toEqual(["01", "02", "03", "04"]);
  expect(close).toHaveBeenCalledTimes(5);
  expect(board().items).toHaveLength(7);
  store.undo();
  expect(board().items).toHaveLength(6);
  store.undo();
  expect(board().items).toEqual([source]);
});
