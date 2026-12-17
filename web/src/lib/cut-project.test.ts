import { TimelineEngine } from "@elah/core";
import { describe, expect, it } from "vitest";
import { canvasSchema, emptyCanvas } from "./canvas";
import { cutMedia, isCut, publishCut } from "./canvas-cut";
import {
  type CutAsset,
  cutFps,
  cutRatio,
  freeStart,
  insertCutMedia,
  readCut,
  relinkCut,
  saveCut,
  seedCut,
  stageFor,
} from "./cut-project";

function asset(id: string, mime = "video/mp4"): CutAsset {
  const name = `${id}.${mime.split("/")[1]}`;
  return {
    id,
    src: `blob:${id}`,
    blob: new Blob(["fixture"]),
    width: 720,
    height: 1280,
    frames: 125,
    audio: true,
    file: {
      root: "output",
      name,
      path: name,
      type: "file",
      mime,
      size_bytes: 7,
      modified_at: 2,
      version: "v1",
      stream_url: "https://example.invalid/private",
      generation: { prompt: "private prompt" },
    },
  };
}
const video = asset("a");
const second = asset("b");
const audio = asset("voice", "audio/wav");
const assets = [video, second, audio];
function setup() {
  const engine = new TimelineEngine({ fps: cutFps });
  engine.loadProject(seedCut(assets));
  const [, main, overlay, dialogue] = engine.getProject().tracks;
  return { engine, main, overlay, dialogue };
}
describe("canvas video projects", () => {
  it("sequences selected shots, keeps audio independent and picks even dimensions", () => {
    const { engine, main, dialogue } = setup();
    expect(engine.getProject().stage).toEqual({ width: 720, height: 1280 });
    expect(
      engine.getClipsOnTrack(main.id).map((c) => [c.assetId, c.startFrame, c.embeddedAudio]),
    ).toEqual([
      ["a", 0, true],
      ["b", 125, true],
    ]);
    expect(engine.getClipsOnTrack(dialogue.id)[0].startFrame).toBe(0);
    expect(engine.getTotalFrames()).toBe(250);
    expect(stageFor({ width: 2160, height: 3840 })).toEqual({ width: 1080, height: 1920 });
    expect(stageFor({ width: 721, height: 1101 })).toEqual({ width: 722, height: 1102 });
  });
  it("shows a familiar ratio for encoder rounding without changing the output", () => {
    const stage = stageFor({ width: 480, height: 854 });
    expect(cutRatio(stage)).toBe("9:16");
    expect(stage).toEqual({ width: 480, height: 854 });
    expect(cutRatio({ width: 854, height: 480 })).toBe("16:9");
    expect(cutRatio({ width: 900, height: 600 })).toBe("3:2");
  });
  it("retains transforms and color adjustments but rejects unsupported effects", () => {
    const { engine, main } = setup();
    const first = engine.getClipsOnTrack(main.id)[0];
    const patch = {
      transform: { x: 0.4, y: 0.6, scale: 1.5, anchor: { x: 0.5, y: 0.5 }, rotation: 0.25 },
      transformModel: "v2" as const,
      crop: { x: 0.1, y: 0, width: 0.8, height: 1 },
      effects: [
        {
          id: "grade",
          kind: "colorGrade",
          params: { contrast: 1.2, exposure: -0.5, saturation: 0.8 },
        },
      ],
    };
    engine.updateClip(first.id, main.id, patch);
    const data = JSON.parse(saveCut("Edit", engine.getProject(), assets));
    expect(relinkCut(readCut(data), assets).clips[main.id][0]).toMatchObject(patch);
    const effect = data.project.clips[main.id][0].effects[0];
    effect.kind = "unknown";
    expect(() => readCut(data)).toThrow();
    effect.kind = "colorGrade";
    effect.params.exposure = 3;
    expect(() => readCut(data)).toThrow();
  });
  it("preserves source time, track edits, transition and caption across a round trip", () => {
    const { engine, main, overlay, dialogue } = setup();
    const [first, second] = engine.getClipsOnTrack(main.id);
    engine.addTransition({
      fromClipId: first.id,
      toClipId: second.id,
      trackId: main.id,
      kind: "fade",
      durationFrames: 12,
    });
    const split = engine.splitClip(first.id, main.id, 50);
    expect(split).toBeTruthy();
    engine.updateTrack(dialogue.id, { muted: true });
    engine.removeTrack(overlay.id);
    engine.addClip({
      type: "text",
      trackId: engine.getProject().tracks[0].id,
      startFrame: 5,
      durationFrames: 60,
      text: { content: "字幕", color: "#fefefe" },
    });
    const json = saveCut("Edit", engine.getProject(), [...assets, asset("unused")]);
    expect(json).not.toMatch(/blob:|private|unused/);
    const doc = readCut(JSON.parse(json));
    const project = relinkCut(
      doc,
      assets.map((a) => ({ ...a, src: `blob:new-${a.id}` })),
    );
    expect(project.clips[main.id][1]).toMatchObject({
      sourceStartFrame: 50,
      startFrame: 50,
      durationFrames: 75,
      src: "blob:new-a",
    });
    expect(project.tracks.find((t) => t.id === dialogue.id)?.muted).toBe(true);
    expect(project.clips[project.tracks[0].id][0].content).toBe("字幕");
    expect(project.transitions).toEqual(engine.getProject().transitions);
    expect(() => relinkCut(doc, [video])).toThrow();
  });
  it("protects locked tracks and inserts at the next free position", () => {
    const { engine, main, overlay } = setup();
    const parts = engine.getClipsOnTrack(main.id);
    expect(freeStart(parts, 30, 50)).toBe(250);
    expect(freeStart([parts[1]], 100, 25)).toBe(100);
    expect(insertCutMedia(engine, video, overlay, 10).startFrame).toBe(10);
    expect(() => insertCutMedia(engine, audio, overlay, 0)).toThrow();
    expect(() => insertCutMedia(engine, video, { ...main, locked: true }, 0)).toThrow();
  });
  it("ignores source URLs and rejects foreign media and corrupted tracks", () => {
    const { engine, main } = setup();
    const value = JSON.parse(saveCut("Edit", engine.getProject(), assets));
    const part = value.project.clips[main.id][0];
    part.src = "https://example.invalid";
    part.scene = { src: part.src };
    expect(readCut(value).project.clips[main.id][0]).not.toHaveProperty("scene");
    expect(relinkCut(readCut(value), assets).clips[main.id][0].src).toBe(video.src);
    expect(() => readCut({ ...value, version: 2 })).toThrow();
    part.assetId = "missing";
    expect(() => readCut(value)).toThrow();
    part.assetId = "a";
    part.startFrame = -1;
    expect(() => readCut(value)).toThrow();
    part.startFrame = 0;
    value.assets[0].file.path = "../media";
    expect(() => readCut(value)).toThrow();
  });
  it("keeps a stable project card without replacing other changes", () => {
    const doc = emptyCanvas();
    const one = publishCut(doc, video.file, "Video");
    const two = publishCut(doc, second.file, "Another");
    doc.items.push(one, two);
    expect(cutMedia(doc, [two, one, one]).map((f) => f.name)).toEqual(["b.mp4", "a.mp4"]);
    expect(cutMedia(doc, [two, one]).map((f) => f.label)).toEqual(["Another", "Video"]);
    const file = {
      ...video.file,
      name: "project.morph-cut.json",
      mime: "application/json",
      path: "saved.json",
    };
    const card = publishCut(doc, file, "Edit");
    expect(isCut(card.file)).toBe(true);
    expect(card.x).toBeGreaterThan(one.x + one.width);
    doc.items.push({ ...card, x: 20 });
    const saved = publishCut(doc, { ...file, path: "revision.json" }, "Revised", card);
    expect(saved).toMatchObject({ id: card.id, x: 20, title: "Revised" });
    expect(canvasSchema.safeParse(doc).success).toBe(true);
    expect(() => publishCut(doc, file, "stale", saved)).toThrow();
    doc.items[2].locked = true;
    expect(() => publishCut(doc, file, "locked", card)).toThrow();
  });
});
