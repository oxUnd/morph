import { unzip, zip } from "fflate";
import { msg } from "@/i18n";
import { type CanvasDocument, canvasSchema } from "./canvas";
import type { ManagedFile } from "./files";

const PACKAGE_LIMIT = 128 * 1024 * 1024;
const FILE_LIMIT = 64 * 1024 * 1024;

export async function canvasPackage(
  document: CanvasDocument,
  load: (id: string) => Promise<Blob>,
): Promise<Blob> {
  const entries: Record<string, Uint8Array> = Object.create(null);
  const media: Record<string, string> = Object.create(null);
  const integrity: Record<string, string> = Object.create(null);
  let bytes = 0;
  for (const item of document.items) {
    if (item.kind !== "file") continue;
    const blob = await load(item.id);
    bytes += blob.size;
    if (blob.size > FILE_LIMIT || bytes > PACKAGE_LIMIT)
      throw new Error(msg("canvas.mediaPackagesSupport64MiBPerFileAnd"));
    const path = `media/${Object.keys(media).length}`;
    entries[path] = new Uint8Array(await blob.arrayBuffer());
    media[item.id] = path;
    integrity[path] = await digest(entries[path]);
  }
  entries["canvas.json"] = new Uint8Array(
    new TextEncoder().encode(
      JSON.stringify({ format: "morph.canvas.package", version: 1, document, media, integrity }),
    ),
  );
  const data = await new Promise<Uint8Array>((resolve, reject) =>
    zip(entries, { level: 0 }, (error, result) => (error ? reject(error) : resolve(result))),
  );
  return new Blob([new Uint8Array(data).buffer], { type: "application/zip" });
}

export async function importCanvasPackage(
  file: File,
  upload: (file: File) => Promise<ManagedFile>,
): Promise<CanvasDocument> {
  if (file.size > PACKAGE_LIMIT + 9 * 1024 * 1024)
    throw new Error(msg("canvas.thisMediaPackageExceeds137MiB"));
  return readPackage(file, upload);
}

async function readPackage(
  file: File,
  upload: (file: File) => Promise<ManagedFile>,
): Promise<CanvasDocument> {
  const data = new Uint8Array(await file.arrayBuffer());
  let size = 0;
  let invalid = false;
  const names = new Set<string>();
  const entries = await new Promise<Record<string, Uint8Array>>((resolve, reject) =>
    unzip(
      data,
      {
        filter: (entry) => {
          size += entry.originalSize;
          const duplicate = names.has(entry.name);
          names.add(entry.name);
          const accepted =
            !duplicate &&
            names.size <= 3001 &&
            /^(canvas\.json|media\/\d+)$/.test(entry.name) &&
            entry.originalSize <= (entry.name === "canvas.json" ? 9 * 1024 * 1024 : FILE_LIMIT) &&
            size <= PACKAGE_LIMIT + 9 * 1024 * 1024;
          if (!accepted) invalid = true;
          return accepted;
        },
      },
      (error, result) => (error ? reject(error) : resolve(result)),
    ),
  );
  if (invalid || !entries["canvas.json"])
    throw new Error(msg("canvas.thePackageContainsInvalidPathsOrExceedsThe"));
  const manifest = JSON.parse(
    new TextDecoder("utf-8", { fatal: true }).decode(entries["canvas.json"]),
  );
  if (
    manifest.format !== "morph.canvas.package" ||
    manifest.version !== 1 ||
    !manifest.media ||
    typeof manifest.media !== "object" ||
    Array.isArray(manifest.media) ||
    !manifest.integrity ||
    typeof manifest.integrity !== "object"
  )
    throw new Error(msg("canvas.thisIsNotAMorphCanvasMediaPackage"));
  const document = canvasSchema.parse(manifest.document);
  const files = document.items.filter((item) => item.kind === "file");
  if (Object.keys(manifest.media).length !== files.length)
    throw new Error(msg("canvas.thePackageMediaManifestIsIncomplete"));
  const paths = new Set<string>();
  for (const item of files) {
    const path = manifest.media[item.id];
    if (typeof path !== "string" || !/^media\/\d+$/.test(path) || !entries[path] || paths.has(path))
      throw new Error(msg("canvas.missingOrDuplicatePackageMedia", { 0: item.file.name }));
    if (
      entries[path].length > FILE_LIMIT ||
      manifest.integrity[path] !== (await digest(entries[path]))
    )
      throw new Error(msg("canvas.corruptPackageMedia", { 0: item.file.name }));
    paths.add(path);
  }
  if (Object.keys(entries).length !== paths.size + 1)
    throw new Error(msg("canvas.thePackageContainsUnlistedMedia"));
  const replacements = new Map<string, ManagedFile>();
  for (const item of files) {
    const content = entries[manifest.media[item.id]];
    const name = item.file.name.split(/[\\/]/).at(-1) || "imported-media";
    replacements.set(
      item.id,
      await upload(new File([new Uint8Array(content).buffer], name, { type: item.file.mime })),
    );
  }
  return canvasSchema.parse({
    ...document,
    items: document.items.map((item) =>
      item.kind === "file" ? { ...item, file: replacements.get(item.id) } : item,
    ),
  });
}

async function digest(value: Uint8Array): Promise<string> {
  const hash = await crypto.subtle.digest("SHA-256", new Uint8Array(value).buffer);
  return Array.from(new Uint8Array(hash), (byte) => byte.toString(16).padStart(2, "0")).join("");
}
