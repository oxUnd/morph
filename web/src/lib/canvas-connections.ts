import type { Rect } from "./canvas";

export function canvasConnectionGeometry(
  source: Rect,
  target: Rect,
  sourceOffset = 0.5,
  targetOffset = 0.5,
) {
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
  const x = horizontal
    ? sourceX + (direction * source.width) / 2
    : source.x + 24 + (source.width - 48) * sourceOffset;
  const y = horizontal
    ? source.y + 24 + (source.height - 48) * sourceOffset
    : sourceY + (direction * source.height) / 2;
  const endX = horizontal
    ? targetX - (direction * target.width) / 2
    : target.x + 24 + (target.width - 48) * targetOffset;
  const endY = horizontal
    ? target.y + 24 + (target.height - 48) * targetOffset
    : targetY - (direction * target.height) / 2;
  const gap = Math.max(0, horizontal ? direction * (endX - x) : direction * (endY - y));
  const bend = Math.min(160, gap / 2);
  const controlX = x + (horizontal ? direction * bend : 0);
  const controlY = y + (horizontal ? 0 : direction * bend);
  const endControlX = endX - (horizontal ? direction * bend : 0);
  const endControlY = endY - (horizontal ? 0 : direction * bend);
  return {
    x,
    y,
    endX,
    endY,
    sourceSide: horizontal ? (direction > 0 ? "right" : "left") : direction > 0 ? "bottom" : "top",
    targetSide: horizontal ? (direction > 0 ? "left" : "right") : direction > 0 ? "top" : "bottom",
    path: `M${x} ${y} C${controlX} ${controlY},${endControlX} ${endControlY},${endX} ${endY}`,
  };
}
