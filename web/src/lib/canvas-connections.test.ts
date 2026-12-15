import { describe, expect, it } from "vitest";
import { canvasConnectionGeometry } from "./canvas-connections";

const source = { x: 0, y: 0, width: 100, height: 80 };

describe("adaptive canvas connections", () => {
  it.each([
    [300, 0, "right", "left", 100, 40, 300, 40],
    [-300, 0, "left", "right", 0, 40, -200, 40],
    [0, 300, "bottom", "top", 50, 80, 50, 300],
    [0, -300, "top", "bottom", 50, 0, 50, -220],
  ] as const)(
    "connects the facing edges for target (%s, %s)",
    (x, y, sourceSide, targetSide, startX, startY, endX, endY) => {
      expect(canvasConnectionGeometry(source, { ...source, x, y })).toMatchObject({
        sourceSide,
        targetSide,
        x: startX,
        y: startY,
        endX,
        endY,
      });
    },
  );

  it("chooses the shorter diagonal and updates when measured bounds change", () => {
    const target = { ...source, x: 130, y: 300 };
    expect(canvasConnectionGeometry(source, target).sourceSide).toBe("bottom");
    expect(canvasConnectionGeometry({ ...source, height: 500 }, target)).toMatchObject({
      sourceSide: "right",
      x: 100,
      y: 250,
      endX: 130,
      endY: 340,
    });
  });

  it.each([
    [120, 75, "120,115 112,119 112,111", "L112 115", "L120 115"],
    [-120, 75, "-20,115 -12,111 -12,119", "L-12 115", "L-20 115"],
    [95, 100, "145,100 141,92 149,92", "L145 92", "L145 100"],
    [95, -100, "145,-20 149,-12 141,-12", "L145 -12", "L145 -20"],
  ] as const)("joins the arrow base on steep links to (%s, %s)", (x, y, arrow, base, tip) => {
    const edge = canvasConnectionGeometry(source, { ...source, x, y });
    expect(edge.arrow).toBe(arrow);
    expect(edge.path.endsWith(base)).toBe(true);
    expect(edge.hitPath.endsWith(tip)).toBe(true);
  });

  it("fits narrow gaps without reversing the arrow", () => {
    expect(canvasConnectionGeometry(source, { ...source, x: 110 }).arrow).toBe(
      "110,40 105,42.5 105,37.5",
    );
    expect(canvasConnectionGeometry(source, { ...source, x: 103 }).arrow).toBeNull();
  });

  it.each([source, { ...source, x: 100 }, { ...source, x: 20, y: 30 }])(
    "keeps touching and overlapping cards finite without an outward loop",
    (target) => {
      const geometry = canvasConnectionGeometry(source, target);
      expect(geometry.arrow).toBeNull();
      expect(geometry.path).not.toMatch(/NaN|Infinity/);
      const coordinates = geometry.path.match(/-?\d+(?:\.\d+)?/g)?.map(Number) ?? [];
      for (let index = 0; index < coordinates.length; index += 2) {
        expect(coordinates[index]).toBeGreaterThanOrEqual(Math.min(geometry.x, geometry.endX));
        expect(coordinates[index]).toBeLessThanOrEqual(Math.max(geometry.x, geometry.endX));
        expect(coordinates[index + 1]).toBeGreaterThanOrEqual(Math.min(geometry.y, geometry.endY));
        expect(coordinates[index + 1]).toBeLessThanOrEqual(Math.max(geometry.y, geometry.endY));
      }
    },
  );
});
