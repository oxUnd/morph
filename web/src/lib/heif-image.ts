import type { HeifImage } from "libheif-js/libheif-wasm/libheif-bundle.mjs";
import { msg } from "@/i18n";
import { fitImage } from "./fit-image";

export async function renderHeif(images: HeifImage[], size: number): Promise<Blob> {
  try {
    const image = images.find((image) => image.is_primary()) ?? images[0];
    if (!image) throw new Error(msg("common.thisHEICFileHasNoPrimaryImage"));
    const width = image.get_width();
    const height = image.get_height();
    if (width <= 0 || height <= 0 || width * height > 64_000_000)
      throw new Error(msg("common.heicPreviewsSupportImagesUpTo64Million"));
    const pixels = new ImageData(width, height);
    await new Promise<void>((resolve, reject) => {
      image.display(pixels, (result) =>
        result ? resolve() : reject(new Error(msg("common.couldNotDecodeTheHEICPrimaryImage"))),
      );
    });
    const original = new OffscreenCanvas(width, height);
    const context = original.getContext("2d");
    if (!context) throw new Error(msg("common.imagePreviewIsUnavailableInThisBrowser"));
    context.putImageData(pixels, 0, 0);
    return await fitImage(original, width, height, size);
  } finally {
    for (const image of images) image.free();
  }
}
