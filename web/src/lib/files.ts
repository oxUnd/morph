export type FileRoot = "workspace" | "output";
export interface MediaInfo {
  width?: number;
  height?: number;
  aspect_width?: number;
  aspect_height?: number;
  duration_seconds?: number;
  frame_rate?: number;
  video_codec?: string;
  has_audio?: boolean;
  audio_codec?: string;
  audio_sample_rate?: number;
  audio_channels?: number;
  audio_bit_rate?: number;
  audio_bit_depth?: number;
  version?: string;
}
export interface FileReference {
  root?: FileRoot;
  path: string;
  artifact?: string;
}
export interface ManagedFile extends FileReference {
  file_id?: string;
  root: FileRoot;
  name: string;
  type: "directory" | "file";
  mime: string;
  size_bytes: number;
  created_at?: number | null;
  modified_at: number;
  version?: string;
  stream_url?: string;
  generation?: {
    prompt?: string;
    tool?: string;
    artifact_id?: string;
    session_id?: string;
    turn_id?: string;
    parameters?: Record<string, unknown>;
  };
}
export function supportsThumbnail(file?: ManagedFile) {
  return file?.type === "file" && /^image\/(png|jpeg|gif|webp)$/.test(file.mime);
}

export interface CanvasFileSource {
  itemId: string;
  file: ManagedFile;
}
export interface FileListing extends ManagedFile {
  total?: number;
  items: ManagedFile[];
  offset: number;
  limit: number;
  has_more: boolean;
}

export function fileReference(value: string, base?: FileReference): FileReference | null {
  if (!value || value.startsWith("#") || value.startsWith("//")) return null;
  if (/^\/api\/sessions\/[^/]+\/files\/content\?/.test(value)) {
    const url = new URL(value, "http://file-manager.local");
    const root = url.searchParams.get("root");
    const artifact = url.searchParams.get("artifact");
    if (artifact && /^art_[\w-]+$/.test(artifact)) return { path: "", artifact };
    if (root !== "workspace" && root !== "output") return null;
    return { root, path: url.searchParams.get("path") ?? "" };
  }
  const artifact = /^\/api\/artifacts\/(art_[\w-]+)$/.exec(value);
  if (artifact) return { path: "", artifact: artifact[1] };
  if (value.startsWith("files://") || value.startsWith("morph-file://")) {
    try {
      const address = value.slice(value.indexOf("://") + 3);
      if (/[?#]/.test(address)) return null;
      const parts = address.split("/");
      if (value.startsWith("morph-file://") && parts[0] !== "workspace" && parts[0] !== "output")
        return null;
      const root =
        parts[0] === "workspace" || parts[0] === "output"
          ? (parts.shift() as FileRoot)
          : "workspace";
      const path = decodeURIComponent(parts.join("/"));
      if (
        !path ||
        hasUnsafeResourceCharacters(path) ||
        path.split("/").some((part) => !part || part === "." || part === "..")
      )
        return null;
      return { root, path };
    } catch {
      return null;
    }
  }
  if (value.startsWith("file:")) {
    try {
      const url = new URL(value);
      if (url.hostname && url.hostname !== "localhost") return null;
      return { path: decodeURIComponent(url.pathname) };
    } catch {
      return null;
    }
  }
  if (/^[a-z][\w+.-]*:/i.test(value) || value.startsWith("/api/")) return null;
  let path: string;
  try {
    path = decodeURIComponent(value.split(/[?#]/, 1)[0] ?? "");
  } catch {
    return null;
  }
  if (path.startsWith("/")) return { path };
  const parent = base?.path.slice(0, base.path.lastIndexOf("/") + 1) ?? "";
  const parts: string[] = [];
  for (const part of `${parent}${path}`.split("/")) {
    if (!part || part === ".") continue;
    if (part === "..") {
      if (!parts.length) return null;
      parts.pop();
    } else parts.push(part);
  }
  return { ...(base?.root ? { root: base.root } : {}), path: parts.join("/") };
}

export function fileQuery(reference: FileReference): string {
  const query = new URLSearchParams({ path: reference.path });
  if (reference.root) query.set("root", reference.root);
  if (reference.artifact) query.set("artifact", reference.artifact);
  return query.toString();
}

export function fileKey(reference: FileReference): string {
  return `${reference.root ?? "session"}:${reference.artifact ?? reference.path}`;
}

export function fileUri(reference: FileReference): string {
  return `morph-file://${reference.root ?? "workspace"}/${reference.path.split("/").map(encodeURIComponent).join("/")}`;
}

export const PREVIEW_MAX_BYTES = 8 * 1024 * 1024;

export function isHtmlFile(file: Pick<ManagedFile, "mime">) {
  return /^text\/html(?:\s*;|$)/i.test(file.mime);
}

export function isHeif(file: Pick<ManagedFile, "mime" | "name">): boolean {
  return /^image\/hei[cf]$/i.test(file.mime) || /\.hei[cf]$/i.test(file.name);
}

export function hasUnsafeResourceCharacters(value: string) {
  return [...value].some(
    (character) =>
      character === "\\" || character.charCodeAt(0) < 32 || character.charCodeAt(0) === 127,
  );
}

export type FileTarget = { root: FileRoot; path: string };
export type FileTag = { name: string; color: string; members: string[] };
export type FileCatalog = { revision: number; tags: FileTag[] };
export type TransferResult =
  | { path: string; error?: never; tags_failed?: boolean }
  | {
      path?: never;
      error: "cancelled" | "quota" | "conflict" | "limit" | "invalid" | "missing" | "failed";
    };
export type FileJob = {
  request_id: string;
  done: boolean;
  bytes: number;
  completed: number;
  results?: TransferResult[];
};
export type UploadSpec = FileTarget & { name: string; size: number };
export type UploadStatus = UploadSpec & {
  offset: number;
  prefix: string;
  done?: boolean;
  final_name?: string;
};
export type ManagerState = {
  revision: number;
  upload_revision: number;
  uploads: Record<string, UploadStatus>;
  trash: Record<string, { root: FileRoot; from: string }>;
  job: Partial<FileJob>;
};
