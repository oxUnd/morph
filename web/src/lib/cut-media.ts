import {
  computeStreamedWaveform,
  mediaLibraryStore,
  scheduleThumbnailById,
  sourceBlobCache,
} from "@elah/core";
import { ALL_FORMATS, BlobSource, Input } from "mediabunny";
import { msg } from "@/i18n";
import { api, errorMessage } from "./api";
import { type CutRequest, mediaType } from "./canvas-cut";
import { type CutAsset, cutFps, maxProjectBytes, readCut, relinkCut, seedCut } from "./cut-project";
import type { ManagedFile } from "./files";

async function inspect(blob: Blob, kind: "video" | "image" | "audio") {
  if (kind === "image") {
    const bitmap = await createImageBitmap(blob);
    const { width, height } = bitmap;
    bitmap.close();
    return { width, height, frames: 3 * cutFps, audio: false };
  }
  const input = new Input({ source: new BlobSource(blob), formats: ALL_FORMATS });
  try {
    const video = await input.getPrimaryVideoTrack();
    const audio = await input.getPrimaryAudioTrack();
    const track = kind === "video" ? video : audio;
    if (!track || !(await track.canDecode())) throw new Error(msg("cut.unsupported"));
    const duration = await input.computeDuration([track]);
    if (!Number.isFinite(duration) || duration <= 0) throw new Error(msg("cut.unsupported"));
    return {
      width: (await video?.getDisplayWidth()) ?? 0,
      height: (await video?.getDisplayHeight()) ?? 0,
      frames: Math.max(1, Math.round(duration * cutFps)),
      audio: !!audio,
    };
  } finally {
    input.dispose();
  }
}

export class CutMedia {
  readonly assets: CutAsset[] = [];
  private controller = new AbortController();
  private peaks = Promise.resolve();
  constructor(private session: string) {}
  dispose() {
    this.controller.abort();
    for (const asset of this.assets) {
      mediaLibraryStore.getState().removeAsset(asset.id);
      sourceBlobCache.unpin(asset.src);
      sourceBlobCache.evict(asset.src);
      URL.revokeObjectURL(asset.src);
    }
    this.assets.length = 0;
  }
  async load(file: ManagedFile, id: string = crypto.randomUUID()) {
    const { signal } = this.controller;
    try {
      const kind = mediaType(file);
      if (!kind) throw new Error(msg("cut.unsupported"));
      const blob = await api.fileContent(this.session, file, false, signal);
      signal.throwIfAborted();
      const info = await inspect(blob, kind);
      signal.throwIfAborted();
      const src = URL.createObjectURL(blob);
      const asset = { id, file, blob, src, ...info };
      this.assets.push(asset);
      sourceBlobCache.pin(src, blob);
      mediaLibraryStore.getState().addAsset({
        id,
        src,
        kind,
        name: file.name,
        durationSec: info.frames / cutFps,
        width: info.width,
        height: info.height,
        hasAudio: info.audio,
        byteSize: blob.size,
        lastModified: file.modified_at,
        addedAt: Date.now(),
      });
      if (kind !== "audio") scheduleThumbnailById(id);
      // Stream one soundtrack at a time, independently of preview readiness.
      if (info.audio) {
        this.peaks = this.peaks
          .then(async () => {
            if (signal.aborted) return;
            const waveform = await computeStreamedWaveform(src, { blobFor: () => blob, signal });
            if (waveform && !signal.aborted)
              mediaLibraryStore.getState().updateAsset(id, { waveform });
          })
          .catch(() => {
            /* Optional waveform. Playback does not depend on it. */
          });
      }
      return asset;
    } catch (error) {
      throw new Error(`${file.name} · ${errorMessage(error)}`);
    }
  }
  async open(request: CutRequest) {
    const { signal } = this.controller;
    if (!request.card) {
      for (const file of request.files) await this.load(file);
      return { project: seedCut(this.assets), name: msg("cut.untitled") };
    }
    const { file } = request.card;
    if (file.size_bytes > maxProjectBytes) throw new Error(msg("cut.invalid"));
    const data = await api.fileContent(this.session, file, false, signal);
    if (data.size > maxProjectBytes) throw new Error(msg("cut.invalid"));
    const doc = readCut(JSON.parse(await data.text()));
    for (const asset of doc.assets) {
      const current = await api.fileMeta(this.session, asset.file, signal);
      if (
        current.type !== "file" ||
        mediaType(current) !== mediaType(asset.file) ||
        current.size_bytes !== asset.file.size_bytes ||
        (asset.file.version && current.version && current.version !== asset.file.version)
      )
        throw new Error(`${asset.file.name} · ${msg("cut.sourceChanged")}`);
      await this.load(current, asset.id);
    }
    return { project: relinkCut(doc, this.assets), name: request.card.title ?? doc.name };
  }
}
