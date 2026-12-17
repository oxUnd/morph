import type { Rect } from "./canvas";

export function canvasConnectionSides(source: Rect, target: Rect) {
  const sourceX = source.x + source.width / 2;
  const sourceY = source.y + source.height / 2;
  const targetX = target.x + target.width / 2;
  const targetY = target.y + target.height / 2;
  const dx = targetX - sourceX;
  const dy = targetY - sourceY;
  const halfWidths = (source.width + target.width) / 2;
  const halfHeights = (source.height + target.height) / 2;
  const horizontalGap = Math.abs(dx) - halfWidths;
  const verticalGap = Math.abs(dy) - halfHeights;
  let horizontal: boolean;
  if (horizontalGap >= 0 && verticalGap >= 0)
    horizontal = horizontalGap ** 2 + dy ** 2 <= dx ** 2 + verticalGap ** 2;
  else if (horizontalGap >= 0) horizontal = true;
  else if (verticalGap >= 0) horizontal = false;
  else
    horizontal = Math.abs(dx) / Math.max(1, halfWidths) >= Math.abs(dy) / Math.max(1, halfHeights);

  const direction = (horizontal ? dx : dy) >= 0 ? 1 : -1;
  return {
    horizontal,
    direction,
    gap: Math.max(0, horizontal ? horizontalGap : verticalGap),
    sourceSide: horizontal ? (direction > 0 ? "right" : "left") : direction > 0 ? "bottom" : "top",
    targetSide: horizontal ? (direction > 0 ? "left" : "right") : direction > 0 ? "top" : "bottom",
  } as const;
}

export function canvasConnectionGeometry(
  source: Rect,
  target: Rect,
  sides = canvasConnectionSides(source, target),
  { mixedSource = false, mixedTarget = false, arrowGap = sides.gap } = {},
) {
  const { horizontal, direction, gap, sourceSide, targetSide } = sides;
  // Center a single port. On a two-way side keep the input above or left of the output.
  const offset = (rect: Rect) => Math.min(24, (horizontal ? rect.height : rect.width) / 6);
  const start = mixedSource ? offset(source) : 0;
  const end = mixedTarget ? -offset(target) : 0;
  const x = source.x + source.width / 2 + (horizontal ? (direction * source.width) / 2 : start);
  const y = source.y + source.height / 2 + (horizontal ? start : (direction * source.height) / 2);
  const endX = target.x + target.width / 2 + (horizontal ? (-direction * target.width) / 2 : end);
  const endY = target.y + target.height / 2 + (horizontal ? end : (-direction * target.height) / 2);
  // Finish the curve before the arrow so even steep bends enter its base centrally.
  const ux = horizontal ? direction : 0;
  const uy = horizontal ? 0 : direction;
  const length = arrowGap >= 8 ? Math.min(8, arrowGap / 2) : 0;
  const baseX = endX - ux * length;
  const baseY = endY - uy * length;
  const half = length / 2;
  const arrow = length
    ? `${endX},${endY} ${baseX - uy * half},${baseY + ux * half} ${baseX + uy * half},${baseY - ux * half}`
    : null;
  const lead = Math.min(4, (gap - length) / 4);
  const curveX = baseX - ux * lead;
  const curveY = baseY - uy * lead;
  const bend = Math.min(160, (gap - length - lead) / 2);
  const controlX = x + ux * bend;
  const controlY = y + uy * bend;
  const endControlX = curveX - ux * bend;
  const endControlY = curveY - uy * bend;
  const curve = `M${x} ${y} C${controlX} ${controlY},${endControlX} ${endControlY},${curveX} ${curveY}`;
  return {
    x,
    y,
    endX,
    endY,
    sourceSide,
    targetSide,
    arrow,
    path: lead ? `${curve} L${baseX} ${baseY}` : curve,
    hitPath: lead ? `${curve} L${endX} ${endY}` : curve,
  };
}
