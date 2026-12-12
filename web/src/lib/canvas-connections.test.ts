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

  it.each([source, { ...source, x: 100 }, { ...source, x: 20, y: 30 }])(
    "keeps touching and overlapping cards finite without an outward loop",
    (target) => {
      const geometry = canvasConnectionGeometry(source, target);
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
