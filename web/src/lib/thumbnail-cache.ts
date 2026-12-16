import { MediaInfoQueue } from "./media-info";

interface Preview {
  blob: Blob;
  src?: string;
  viewers: number;
}

// Scoped to one owner workspace. Keep the browser's image identity stable even
// when the viewport evicts a card. A live viewer can outlast a cache entry.
export class ThumbnailCache {
  private entries = new Map<string, Preview>();
  private bytes = 0;
  private requests = new MediaInfoQueue(2, 300);

  constructor(private budget = 32 * 1024 * 1024) {}

  peek(url: string) {
    return this.entries.get(url)?.blob;
  }

  acquire(url: string, blob: Blob) {
    const entry = this.entries.get(url);
    if (!entry || entry.blob !== blob) {
      const src = URL.createObjectURL(blob);
      return { src, release: () => URL.revokeObjectURL(src) };
    }
    this.entries.delete(url);
    this.entries.set(url, entry);
    entry.src ??= URL.createObjectURL(blob);
    const src = entry.src;
    entry.viewers++;
    return {
      src,
      release: () => {
        entry.viewers--;
        if (!entry.viewers && this.entries.get(url) !== entry) URL.revokeObjectURL(src);
      },
    };
  }

  private evict(url: string, entry: Preview) {
    this.entries.delete(url);
    this.bytes -= entry.blob.size;
    if (!entry.viewers && entry.src) URL.revokeObjectURL(entry.src);
  }

  clear() {
    for (const [url, entry] of this.entries) this.evict(url, entry);
  }

  load(url: string, signal: AbortSignal) {
    return this.requests.run(async () => {
      if (signal.aborted) throw signal.reason;
      const hit = this.peek(url);
      if (hit) return hit;
      const response = await fetch(url, { signal });
      if (!response.ok) return null;
      const image = await response.blob();
      if (signal.aborted) throw signal.reason;
      if (!image.size || image.size > this.budget || this.entries.has(url)) return image;
      while (this.bytes + image.size > this.budget) {
        const oldest = this.entries.entries().next().value;
        if (!oldest) break;
        this.evict(...oldest);
      }
      this.bytes += image.size;
      this.entries.set(url, { blob: image, viewers: 0 });
      return image;
    }, signal);
  }
}
