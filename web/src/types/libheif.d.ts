declare module "libheif-js/libheif-wasm/libheif-bundle.mjs" {
  export interface HeifImage {
    get_width(): number;
    get_height(): number;
    is_primary(): boolean;
    display(image: ImageData, done: (result: ImageData | null) => void): void;
    free(): void;
  }
  export default function createHeif(): Promise<{
    HeifDecoder: new () => { decode(data: Uint8Array): HeifImage[] };
  }>;
}
