import type { HeifImage } from "libheif-js/libheif-wasm/libheif-bundle.mjs";
import { fitImage } from "./fit-image";

export async function renderHeif(images: HeifImage[], size: number): Promise<Blob> {
  try {
    const image = images.find((image) => image.is_primary()) ?? images[0];
    if (!image) throw new Error("This HEIC file has no primary image.");
    const width = image.get_width();
    const height = image.get_height();
    if (width <= 0 || height <= 0 || width * height > 64_000_000)
      throw new Error("HEIC previews support images up to 64 million pixels.");
    const pixels = new ImageData(width, height);
    await new Promise<void>((resolve, reject) => {
      image.display(pixels, (result) =>
        result ? resolve() : reject(new Error("Could not decode the HEIC primary image.")),
      );
    });
    const original = new OffscreenCanvas(width, height);
    const context = original.getContext("2d");
    if (!context) throw new Error("Image preview is unavailable in this browser.");
    context.putImageData(pixels, 0, 0);
    return await fitImage(original, width, height, size);
  } finally {
    for (const image of images) image.free();
  }
}
