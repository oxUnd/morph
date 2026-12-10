import { type IRangeRequestClient, parseContentRange, tokenizer } from "@tokenizer/range";
import { parseFromTokenizer, selectCover } from "music-metadata";

export async function mediaCover(
  url: string,
  mime: string,
  size: number,
  headers: Record<string, string>,
): Promise<Blob | null> {
  const controller = new AbortController();
  let bytes = 0;
  let requests = 0;
  const limit = 8 * 1024 * 1024;
  const client: IRangeRequestClient = {
    abort: () => controller.abort(),
    getHeadInfo: async () => ({ size, mimeType: mime, acceptPartialRequests: true, url }),
    async getResponse(method, range) {
      if (++requests > 64 || !range || range[1] - range[0] + 1 > limit - bytes)
        throw new Error("Cover metadata exceeds the preview limit.");
      const response = await fetch(url, {
        method,
        headers: { ...headers, Range: `bytes=${range[0]}-${range[1]}` },
        signal: controller.signal,
      });
      if (response.status !== 206) {
        await response.body?.cancel();
        throw new Error("File cover preview requires authorized byte-range reads.");
      }
      const contentRange = parseContentRange(response.headers.get("Content-Range") ?? "");
      const length = Number(response.headers.get("Content-Length"));
      if (
        !Number.isSafeInteger(length) ||
        length < 1 ||
        length > limit - bytes ||
        length > range[1] - range[0] + 1
      ) {
        await response.body?.cancel();
        throw new Error("Invalid cover metadata range.");
      }
      bytes += length;
      return {
        size,
        mimeType: mime,
        acceptPartialRequests: true,
        contentRange,
        arrayBuffer: async () => new Uint8Array(await response.arrayBuffer()),
        discardBody: async () => {
          await response.body?.cancel();
        },
      };
    },
  };
  const reader = await tokenizer(client, {
    minimumChunkSize: 4096,
    maxBufferSize: limit,
    abortSignal: controller.signal,
  });
  try {
    const metadata = await parseFromTokenizer(reader, {
      duration: false,
      skipPostHeaders: true,
      maxMemoryAllocation: limit,
      maxMetadataEntries: 10000,
    });
    const cover = selectCover(metadata.common.picture);
    if (!cover || cover.data.byteLength > limit || !/^image\/(jpeg|png|webp)$/i.test(cover.format))
      return null;
    return new Blob([new Uint8Array(cover.data)], { type: cover.format });
  } finally {
    await reader.close();
    controller.abort();
  }
}
