import { msg } from "@/i18n";
import { type FileReference, fileKey } from "./files";

export interface ShareLink {
  id: string;
  created_at: number;
}

export interface SharedFile {
  reference: FileReference;
  name: string;
  mime: string;
  size_bytes: number;
  data: string;
}

export interface SharedResponse {
  content: string;
  files: SharedFile[];
  created_at: number;
}

export const shareIdValid = (id: string) => /^shr_[a-f0-9]{64}$/.test(id);

export function shareUrl(id: string): string {
  if (!shareIdValid(id)) throw new Error(msg("common.theServerReturnedAnInvalidSharingLink"));
  return new URL(`/share#${id}`, window.location.origin).href;
}

export const sharedImage = (file: SharedFile) =>
  /^image\/(png|jpeg|gif|webp|avif|bmp)$/.test(file.mime);

export function sharedImageUrl(file: SharedFile): string | undefined {
  return sharedImage(file) ? `data:${file.mime};base64,${file.data}` : undefined;
}

export function sharedFileIndex(files: SharedFile[], reference: FileReference): number {
  return files.findIndex((file) => fileKey(file.reference) === fileKey(reference));
}

export function downloadSharedFile(file: SharedFile) {
  const binary = atob(file.data);
  const bytes = Uint8Array.from(binary, (character) => character.charCodeAt(0));
  const url = URL.createObjectURL(new Blob([bytes], { type: "application/octet-stream" }));
  const anchor = document.createElement("a");
  anchor.href = url;
  anchor.download = file.name;
  anchor.rel = "noreferrer noopener";
  anchor.click();
  window.setTimeout(() => URL.revokeObjectURL(url), 1000);
}
