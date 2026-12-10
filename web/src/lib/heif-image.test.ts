import { afterEach, expect, it, vi } from "vitest";
import { renderHeif } from "./heif-image";

afterEach(() => vi.unstubAllGlobals());

it("assembles the designated primary image instead of selecting a tile or auxiliary depth image", async () => {
  const display = vi.fn((pixels, done) => done(pixels));
  const auxiliary = {
    get_width: () => 9000,
    get_height: () => 9000,
    is_primary: () => false,
    display: vi.fn(),
    free: vi.fn(),
  };
  const primary = {
    get_width: () => 4,
    get_height: () => 3,
    is_primary: () => true,
    display,
    free: vi.fn(),
  };
  vi.stubGlobal(
    "ImageData",
    class {
      constructor(
        public width: number,
        public height: number,
      ) {}
    },
  );
  const convert = vi.fn().mockResolvedValue(new Blob(["jpeg"]));
  vi.stubGlobal(
    "OffscreenCanvas",
    class {
      constructor(
        public width: number,
        public height: number,
      ) {}
      getContext() {
        return { putImageData: vi.fn(), fillRect: vi.fn(), drawImage: vi.fn() };
      }
      convertToBlob = convert;
    },
  );
  await renderHeif([auxiliary, primary], 256);
  expect(display).toHaveBeenCalledOnce();
  expect(auxiliary.display).not.toHaveBeenCalled();
  expect(auxiliary.free).toHaveBeenCalledOnce();
  expect(primary.free).toHaveBeenCalledOnce();
});

it("rejects excessive dimensions before allocating pixels and frees decoder handles on failure", async () => {
  const image = {
    get_width: () => 9000,
    get_height: () => 9000,
    is_primary: () => true,
    display: vi.fn(),
    free: vi.fn(),
  };
  await expect(renderHeif([image], 256)).rejects.toThrow("64 million pixels");
  expect(image.display).not.toHaveBeenCalled();
  expect(image.free).toHaveBeenCalledOnce();
});
