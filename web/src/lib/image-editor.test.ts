import { describe, expect, it } from "vitest";
import {
  expansionRatio,
  expansionSize,
  moveImageRegion,
  overlappingAnnotations,
  ratioCrop,
  resizeImageRegion,
} from "./image-editor";

describe("image editing geometry", () => {
  it("uses source pixels for crop ratios on a nonsquare image", () => {
    const size = { width: 1200, height: 800 };
    const crop = ratioCrop(size, "9:16");
    expect((crop.width * size.width) / (crop.height * size.height)).toBeCloseTo(9 / 16);
    expect(crop.y).toBe(0);
    expect(crop.x).toBeGreaterThan(0);
  });
  it("keeps a moved selection entirely within its source", () => {
    expect(moveImageRegion({ x: 10, y: 20, width: 30, height: 40 }, { x: 200, y: -200 })).toEqual({
      x: 70,
      y: 0,
      width: 30,
      height: 40,
    });
  });
  it("preserves a locked pixel ratio when resizing against an image edge", () => {
    const crop = resizeImageRegion(
      { x: 20, y: 20, width: 20, height: 20 },
      "se",
      { x: 200, y: 200 },
      "1:1",
      { width: 1200, height: 800 },
    );
    expect(crop.width * 1200).toBeCloseTo(crop.height * 800);
    expect(crop.x + crop.width).toBeLessThanOrEqual(100);
    expect(crop.y + crop.height).toBeLessThanOrEqual(100);
  });
  it("maps asymmetric padding to the same integer origin and output bounds", () => {
    expect(
      expansionSize({ width: 101, height: 81 }, { left: 0, top: 10, right: 50, bottom: 0 }),
    ).toEqual({ x: 0, y: 8, width: 152, height: 89 });
  });
  it("expands the necessary axis instead of cropping to the requested ratio", () => {
    const size = { width: 1200, height: 800 };
    for (const ratio of ["9:16", "16:9", "1:1"]) {
      const expanded = expansionSize(size, expansionRatio(size, ratio));
      const [wide, high] = ratio.split(":").map(Number);
      expect(expanded.width / expanded.height).toBeCloseTo(wide / high, 2);
      expect(expanded.width).toBeGreaterThanOrEqual(size.width);
      expect(expanded.height).toBeGreaterThanOrEqual(size.height);
    }
  });
  it("reports intersecting annotations but leaves touching areas independent", () => {
    const note = (id: string, x: number) => ({
      id,
      label: id,
      region: { x, y: 10, width: 20, height: 20 },
    });
    expect(overlappingAnnotations([note("one", 10), note("two", 20), note("three", 40)])).toEqual([
      "1 / 2",
    ]);
  });
});
