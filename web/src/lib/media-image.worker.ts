import type { MediaImageRequest } from "./media-image";

async function convert(request: MediaImageRequest): Promise<Blob | null> {
  if (request.kind !== "heif") {
    const { mediaCover } = await import("./media-cover");
    const cover = await mediaCover(request.url, request.mime, request.bytes, request.headers);
    if (!cover) return null;
    const { fitImage } = await import("./fit-image");
    const image = await createImageBitmap(cover);
    try {
      return await fitImage(image, image.width, image.height, request.size);
    } finally {
      image.close();
    }
  }
  if (request.bytes > 64 * 1024 * 1024)
    throw new Error("HEIC previews support files up to 64 MiB.");
  const response = await fetch(request.url, { headers: request.headers });
  if (!response.ok) throw new Error("Could not read this HEIC file.");
  const reader = response.body?.getReader();
  if (!reader) throw new Error("Could not read this HEIC file.");
  const chunks: Uint8Array<ArrayBuffer>[] = [];
  let bytes = 0;
  try {
    while (true) {
      const chunk = await reader.read();
      if (chunk.done) break;
      bytes += chunk.value.byteLength;
      if (bytes > 64 * 1024 * 1024) throw new Error("HEIC previews support files up to 64 MiB.");
      chunks.push(new Uint8Array(chunk.value));
    }
  } finally {
    await reader.cancel();
  }
  const blob = new Blob(chunks);
  const { default: createHeif } = await import("libheif-js/libheif-wasm/libheif-bundle.mjs");
  const { renderHeif } = await import("./heif-image");
  const libheif = await createHeif();
  const images = new libheif.HeifDecoder().decode(new Uint8Array(await blob.arrayBuffer()));
  return renderHeif(images, request.size);
}

self.onmessage = async (event: MessageEvent<MediaImageRequest>) => {
  try {
    self.postMessage({ blob: await convert(event.data) });
  } catch (error) {
    self.postMessage({
      error: error instanceof Error ? error.message : "Could not prepare media preview.",
    });
  }
};
