import { describe, expect, it } from "vitest";
import { followSettings } from "./canvas-follow";

const controls = {
  sizes: [{ value: "720p", label: "720p" }],
  default_size: "720p",
  ratios: ["16:9", "9:16", "1:1"],
  duration_mode: "exact" as const,
  durations: Array.from({ length: 12 }, (_, i) => i + 4),
  min_duration: 4,
  max_duration: 15,
  default_duration: 5,
  reference_video_min_seconds: 2,
  reference_video_max_seconds: 15,
  reference_video_total_seconds: 15,
};
function video(seconds: number, id = "a") {
  return {
    id,
    label: id,
    kind: "video",
    subject: false,
    file: {
      name: id,
      path: id,
      root: "workspace" as const,
      type: "file" as const,
      mime: "video/mp4",
      size_bytes: 5,
      modified_at: 1,
    },
    info: { duration_seconds: seconds, width: 1920, height: 1080 },
  };
}
const photo = { ...video(0, "photo"), kind: "image", info: { width: 1080, height: 1920 } };
describe("linked Canvas generation settings", () => {
  it("fits a 2:3 cover to supported video ratios and respects explicit choices", () => {
    const cover = { ...video(0), kind: "image", info: { width: 1664, height: 2496 } };
    const catalog = { ...controls, ratios: [...controls.ratios, "3:4"] };
    const result = followSettings(catalog, true, {}, [cover]);
    expect(result.error).toBeFalsy();
    expect(result.resolved.ratio).toBe("3:4");
    expect(followSettings(catalog, true, { ratio: "9:16" }, [cover]).resolved.ratio).toBe("9:16");
    expect(followSettings({ ...catalog, ratios: [] }, true, {}, [cover]).error).toBeFalsy();
  });

  it("drops legacy image ratios on format and reference changes", () => {
    const image = { ...controls, sizes: [{ value: "2496x1664", label: "Landscape" }] };
    const field = followSettings(image, false, { ratio: "16:9", count: 2 }, [photo]).fields[0];
    expect(field.change("set:2496x1664")).toEqual({ size: "2496x1664", count: 2 });
    expect(field.change("node:photo")).toEqual({ ratio_source: "node:photo", count: 2 });
  });

  it("tracks the selected video, independent of reference order and resolution", () => {
    const result = followSettings(controls, true, {}, [photo, video(11.96)]);
    expect(result.error).toBeUndefined();
    expect(result.resolved).toEqual({ duration: 12, ratio: "16:9" });
    expect(followSettings(controls, true, {}, [video(10), photo]).resolved.duration).toBe(10);
    const override = result.fields[1].change("node:photo");
    expect(followSettings(controls, true, override, [video(10), photo]).resolved).toMatchObject({
      ratio: "9:16",
      duration: 10,
    });
  });
  it("retains manual choices, relinks explicitly and respects model default", () => {
    const next = followSettings(controls, true, { duration: 8, ratio: "1:1" }, [video(10)]);
    expect(next.resolved.duration).toBe(8);
    expect(
      followSettings(controls, true, next.fields[0].change("auto"), [video(12)]).resolved.duration,
    ).toBe(12);
    expect(
      followSettings(controls, true, next.fields[0].change("model"), [video(12)]).resolved.duration,
    ).toBeUndefined();
  });
  it("prioritizes a subject and falls back to audio with an image", () => {
    expect(
      followSettings(controls, true, {}, [video(5), { ...video(9, "b"), subject: true }]).resolved
        .duration,
    ).toBe(9);
    expect(
      followSettings(controls, true, {}, [photo, { ...video(13), kind: "audio" }]).resolved,
    ).toEqual({ duration: 13, ratio: "9:16" });
  });
  it("requires an explicit decision on an unsupported output", () => {
    const out = followSettings({ ...controls, durations: [5, 10, 15] }, true, {}, [video(12)]);
    expect(out.error).toContain("10s or 15s");
    expect(out.resolved.duration).toBeUndefined();
    expect(out.trim).toBeUndefined();
  });
  it("blocks a long input even with a short output and checks total seconds", () => {
    const single = followSettings(controls, true, { duration: 5 }, [video(18)]);
    expect(single.error).toContain("18s");
    expect(single.trim?.length).toBe(15);
    const pair = followSettings(controls, true, { duration: 5 }, [video(9), video(8, "b")]);
    expect(pair.error).toContain("17s");
    expect(pair.trim?.length).toBe(7);
    expect(followSettings(controls, true, { duration: 5 }, [video(15.02)]).error).toBeTruthy();
  });
  it("maps portrait images to supported image sizes and flags missing sources", () => {
    const sizes = [
      { label: "Square", value: "2048x2048" },
      { label: "Portrait", value: "1584x2816" },
    ];
    expect(followSettings({ ...controls, sizes }, false, {}, [photo]).resolved.size).toBe(
      "1584x2816",
    );
    expect(
      followSettings(controls, true, { duration_source: "node:b" }, [video(10)]).error,
    ).toContain("removed");
  });
});
