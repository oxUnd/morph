import {
  type Clip,
  isClipAllowedOnTrack,
  type Project,
  TimelineEngine,
  type Track,
} from "@elah/core";
import { z } from "zod";
import { msg } from "@/i18n";
import { fileSchema } from "./canvas";
import { mediaType } from "./canvas-cut";
import type { ManagedFile } from "./files";
import { mediaAspectRatio } from "./media-info";

export const cutFps = 25;
export const maxProjectBytes = 4 * 1024 * 1024;
export interface CutAsset {
  id: string;
  file: ManagedFile;
  src: string;
  blob: Blob;
  width: number;
  height: number;
  frames: number;
  audio: boolean;
}

// Only durable editing data crosses the file boundary. In particular, never
// restore SDK source URLs, executable scenes or arbitrary nested projects.
const id = z
  .string()
  .regex(/^[a-zA-Z0-9_-]{1,128}$/)
  .refine((value) => !(value in Object.prototype));
const frame = z
  .int()
  .min(0)
  .max(cutFps * 86400);
const duration = frame.min(1);
const dimension = z.int().min(2).max(1920).multipleOf(2);
const number = z.number().min(-100000).max(100000);
const point = z.object({ x: number, y: number });
const color = z.string().regex(/^#[0-9a-f]{6}$/i);
const clip = z.object({
  id,
  trackId: id,
  type: z.enum(["video", "image", "audio", "text"]),
  name: z.string().max(4096),
  startFrame: frame,
  durationFrames: duration,
  sourceStartFrame: frame,
  sourceDurationFrames: duration,
  assetId: id.optional(),
  assetFrames: duration.optional(),
  linkId: id.optional(),
  speed: z.number().min(0.25).max(4).optional(),
  volume: z.number().min(0).max(4).optional(),
  opacity: z.number().min(0).max(1).optional(),
  disabled: z.boolean().optional(),
  locked: z.boolean().optional(),
  transform: point
    .extend({
      scale: number,
      rotation: number,
      anchor: point,
      scaleX: number.optional(),
      scaleY: number.optional(),
    })
    .optional(),
  transformModel: z.literal("v2").optional(),
  crop: z
    .object({
      x: z.number().min(0).max(1),
      y: z.number().min(0).max(1),
      width: z.number().positive().max(1),
      height: z.number().positive().max(1),
    })
    .refine((c) => c.x + c.width <= 1 + Number.EPSILON && c.y + c.height <= 1 + Number.EPSILON)
    .optional(),
  effects: z
    .array(
      z.object({
        id,
        kind: z.literal("colorGrade"),
        params: z.object({
          exposure: z.number().min(-2).max(2),
          contrast: z.number().min(0).max(2),
          saturation: z.number().min(0).max(2),
        }),
      }),
    )
    .max(1)
    .optional(),
  content: z.string().max(4096).optional(),
  fontSize: z.number().min(1).max(512).optional(),
  color: color.optional(),
  fontFamily: z.literal("sans-serif").optional(),
  textAlign: z.literal("center").optional(),
  textOutline: z.object({ color, width: z.number().min(0).max(32) }).optional(),
});
const track = z.object({
  id,
  name: z.string().max(256),
  kind: z.enum(["video", "audio", "elements"]),
  order: z.int().nonnegative(),
  height: z.number().min(16).max(512),
  locked: z.boolean(),
  disabled: z.boolean(),
  muted: z.boolean(),
  solo: z.boolean(),
  volume: z.number().min(0).max(4).optional(),
});
const asset = z.object({
  id,
  file: fileSchema.omit({ generation: true }).extend({
    path: z
      .string()
      .min(1)
      .max(4096)
      .refine(
        (path) => !path.startsWith("/") && !path.split("/").includes("..") && !path.includes("\\"),
      ),
  }),
});
const documentSchema = z.object({
  format: z.literal("morph.cut"),
  version: z.literal(1),
  name: z.string().trim().min(1).max(120),
  assets: z.array(asset).max(300),
  project: z.object({
    id,
    version: z.literal(1),
    fps: z.literal(cutFps),
    stage: z.object({ width: dimension, height: dimension }),
    tracks: z.array(track).min(1).max(128),
    clips: z.record(id, z.array(clip).max(5000)),
    transitions: z
      .array(
        z.object({
          id,
          trackId: id,
          fromClipId: id,
          toClipId: id,
          startFrame: z
            .int()
            .min(-1500)
            .max(86400 * cutFps),
          durationFrames: duration,
          kind: z.enum(["fade", "slide", "wipe"]),
          direction: z.enum(["left", "right", "up", "down"]).optional(),
          easing: z.enum(["linear", "ease-in", "ease-out"]).optional(),
        }),
      )
      .max(5000),
  }),
});
export type CutDocument = z.infer<typeof documentSchema>;
export function readCut(value: unknown): CutDocument {
  const parsed = documentSchema.safeParse(value);
  const invalid = new Error(msg("cut.invalid"));
  if (!parsed.success) throw invalid;
  const { project, assets } = parsed.data;
  const media = new Map(assets.map((a) => [a.id, mediaType(a.file)]));
  const ids = new Set<string>();
  if (
    media.size !== assets.length ||
    [...media.values()].some((v) => !v) ||
    Object.keys(project.clips).length !== project.tracks.length
  )
    throw invalid;
  for (const [order, track] of project.tracks.entries()) {
    if (ids.has(track.id) || track.order !== order || !project.clips[track.id]) throw invalid;
    ids.add(track.id);
    let end = 0;
    for (const part of project.clips[track.id].sort((a, b) => a.startFrame - b.startFrame)) {
      if (
        ids.has(part.id) ||
        part.trackId !== track.id ||
        !isClipAllowedOnTrack(part.type, track.kind) ||
        part.startFrame < end ||
        (part.type === "text"
          ? part.assetId !== undefined
          : !part.assetId || media.get(part.assetId) !== part.type)
      )
        throw invalid;
      ids.add(part.id);
      end = endOf(part);
    }
  }
  for (const transition of project.transitions) {
    const list = project.clips[transition.trackId];
    if (
      !list?.some((part) => part.id === transition.fromClipId) ||
      !list.some((part) => part.id === transition.toClipId)
    )
      throw invalid;
  }
  return parsed.data;
}
export function saveCut(name: string, project: Project, assets: CutAsset[]) {
  const used = new Set(
    Object.values(project.clips)
      .flat()
      .map((c) => c.assetId),
  );
  const document = readCut({
    format: "morph.cut",
    version: 1,
    name,
    project: { ...project, tracks: project.tracks.map((track, order) => ({ ...track, order })) },
    assets: assets.filter((a) => used.has(a.id)),
  });
  const json = JSON.stringify(document, null, 2);
  if (new Blob([json]).size > maxProjectBytes) throw new Error(msg("cut.invalid"));
  return json;
}

export function relinkCut(doc: CutDocument, assets: CutAsset[]): Project {
  const byId = new Map(assets.map((a) => [a.id, a]));
  const clips: Project["clips"] = {};
  for (const [key, list] of Object.entries(doc.project.clips)) {
    clips[key] = list.map((c) => {
      if (c.type === "text") return c;
      const a = c.assetId && byId.get(c.assetId);
      if (
        !a ||
        (c.type !== "image" &&
          c.sourceStartFrame + Math.floor(c.durationFrames * (c.speed ?? 1)) > a.frames)
      )
        throw new Error(msg("cut.sourceChanged"));
      return {
        ...c,
        src: a.src,
        assetFrames: c.type === "image" ? undefined : a.frames,
        embeddedAudio: c.type === "video" && a.audio,
      };
    });
  }
  return { ...doc.project, clips };
}

export function stageFor(asset?: Pick<CutAsset, "width" | "height">) {
  if (!asset?.width || !asset.height) return { width: 1920, height: 1080 };
  const scale = Math.min(
    1,
    1920 / Math.max(asset.width, asset.height),
    1080 / Math.min(asset.width, asset.height),
  );
  const even = (n: number) => Math.max(2, Math.round((n * scale) / 2) * 2);
  return { width: even(asset.width), height: even(asset.height) };
}
// Encoder alignment can round a standard display ratio by one pixel.
export function cutRatio({ width, height }: { width: number; height: number }) {
  for (const [w, h] of [
    [9, 16],
    [16, 9],
    [3, 4],
    [4, 3],
    [1, 1],
  ]) {
    if (Math.abs(width * h - height * w) <= Math.max(w, h)) return `${w}:${h}`;
  }
  return mediaAspectRatio({ width, height });
}

export function endOf(c: Clip) {
  return c.startFrame + c.durationFrames;
}
export function freeStart(clips: Clip[], frame: number, length: number) {
  let start = frame;
  for (const clip of [...clips].sort((a, b) => a.startFrame - b.startFrame)) {
    if (endOf(clip) > start && clip.startFrame < start + length) start = endOf(clip);
  }
  return start;
}

export function insertCutMedia(engine: TimelineEngine, asset: CutAsset, target: Track, at: number) {
  const type = mediaType(asset.file);
  if (
    !type ||
    target.locked ||
    target.disabled ||
    (type === "audio" ? target.kind !== "audio" : target.kind !== "video")
  )
    throw new Error(msg("cut.trackUnavailable"));
  const startFrame = freeStart(engine.getClipsOnTrack(target.id), at, asset.frames);
  const newClip = engine.addClip({
    type,
    name: asset.file.name,
    trackId: target.id,
    startFrame,
    durationFrames: asset.frames,
    assetId: asset.id,
    src: asset.src,
  });
  if (type !== "image")
    engine.updateClip(newClip.id, target.id, {
      assetFrames: asset.frames,
      embeddedAudio: type === "video" && asset.audio,
    });
  return newClip;
}
export function seedCut(assets: CutAsset[]): Project {
  const engine = new TimelineEngine({
    fps: cutFps,
    stage: stageFor(assets.find((a) => a.width)),
    defaultTrackHeight: 60,
    initialTracks: [
      { kind: "elements", name: msg("cut.subtitles"), height: 48 },
      { kind: "video", name: msg("cut.main"), height: 96 },
      { kind: "video", name: msg("cut.overlay") },
      { kind: "audio", name: msg("cut.voice") },
      { kind: "audio", name: msg("cut.effects") },
      { kind: "audio", name: msg("cut.music") },
    ],
  });
  const [, video, , audio] = engine.getProject().tracks;
  let videoEnd = 0,
    audioEnd = 0;
  engine.batch(() => {
    for (const a of assets) {
      if (mediaType(a.file) === "audio")
        audioEnd = endOf(insertCutMedia(engine, a, audio, audioEnd));
      else videoEnd = endOf(insertCutMedia(engine, a, video, videoEnd));
    }
  });
  return engine.getProject();
}
