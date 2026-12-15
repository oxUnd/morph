import { msg } from "@/i18n";
import { bounds, type CanvasItem, canvasSelection, type Point, type Rect } from "./canvas";
export type Frame = Extract<CanvasItem, { kind: "frame" }>;
export type Arrangement = Frame["arrangement"] | "fit" | "free";
export function inside(item: Rect, frame: Rect) {
  return (
    item.x >= frame.x &&
    item.y >= frame.y &&
    item.x + item.width <= frame.x + frame.width &&
    item.y + item.height <= frame.y + frame.height
  );
}
export function frameMembers(frame: Frame, layout: CanvasItem[]) {
  return layout
    .filter(
      (i) =>
        i.group === frame.id || (!i.group && i.kind !== "frame" && !i.locked && inside(i, frame)),
    )
    .sort((a, b) => a.y - b.y || a.x - b.x);
}
export function visibleLayout(layout: CanvasItem[], reveal: string[] = []) {
  if (!layout.some((item) => item.kind === "frame" && item.collapsed)) return layout;
  const visible = new Set(reveal);
  const parent = new Map(layout.map((item) => [item.id, item.group]));
  for (const id of visible) {
    const group = parent.get(id);
    if (group) visible.add(group);
  }
  const expanded = layout.map((item) =>
    item.kind === "frame" && item.collapsed && (item.locked || visible.has(item.id))
      ? { ...item, collapsed: false }
      : item,
  );
  layout = expanded;
  const folded = layout.filter((item) => item.kind === "frame" && item.collapsed);
  if (!folded.length) return layout;
  const hidden = canvasSelection(
    layout,
    folded.map((i) => i.id),
  );
  const enclosed = new Set(
    folded.flatMap((frame) =>
      frame.kind === "frame"
        ? frameMembers(frame, layout)
            .filter((i) => !i.group && !visible.has(i.id))
            .map((i) => i.id)
        : [],
    ),
  );
  return layout.flatMap((item) => {
    if (enclosed.has(item.id)) return [];
    if (item.group && hidden.has(item.group)) return [];
    return item.kind === "frame" && item.collapsed
      ? [{ ...item, height: 30, width: Math.min(300, item.width) }]
      : [item];
  });
}
export function arrangeFrame(
  items: CanvasItem[],
  layout: CanvasItem[],
  frame: Frame,
  mode: Arrangement,
  columns = 3,
  order?: string[],
) {
  if (frame.locked) throw new Error(msg("canvas.unlockThisFrameFirst"));
  if (mode === "free")
    return items.map((i) =>
      i.id === frame.id ? { ...frame, arrangement: undefined, columns: undefined } : i,
    );
  if (!Number.isInteger(columns) || columns < 1 || columns > 12)
    throw new Error(msg("canvas.invalidFrameColumns"));
  const members = frameMembers(frame, layout);
  if (!members.length) throw new Error(msg("canvas.addCardsToTheFrameFirst"));
  if (order) members.sort((a, b) => order.indexOf(a.id) - order.indexOf(b.id));
  const positions = new Map<string, Point>();
  const rect = bounds(members);
  if (!rect) throw new Error(msg("common.emptyFrame"));
  let x = frame.x,
    y = frame.y,
    width = rect.width + 48,
    height = rect.height + 72;
  if (mode === "fit") {
    x = rect.x - 24;
    y = rect.y - 48;
  } else {
    if (members.some((i) => i.locked || i.kind === "frame"))
      throw new Error(msg("canvas.automaticLayoutsRequireUnlockedCardsWithoutNestedFrames"));
    const count =
      mode === "column" ? 1 : mode === "row" ? members.length : Math.min(columns, members.length);
    const cell = Math.max(...members.map((i) => i.width));
    let top = y + 48;
    width = 48 + count * cell + (count - 1) * 24;
    for (let start = 0; start < members.length; start += count) {
      const row = members.slice(start, start + count);
      row.forEach((item, index) => {
        positions.set(item.id, { x: x + 24 + index * (cell + 24), y: top });
      });
      top += Math.max(...row.map((i) => i.height)) + 24;
    }
    height = top - y;
  }
  if (width > 2400 || height > 2400 || x < -100000 || y < -100000)
    throw new Error(msg("canvas.layoutExceedsFrameLimitsUseFewerCardsOr"));
  const ids = new Set(members.map((i) => i.id));
  return items.map((item) => {
    if (item.id === frame.id)
      return {
        ...frame,
        x,
        y,
        width,
        height,
        collapsed: false,
        arrangement: mode === "fit" ? frame.arrangement : mode,
        columns: mode === "fit" ? frame.columns : columns,
      };
    if (ids.has(item.id)) return { ...item, ...positions.get(item.id), group: frame.id };
    return item;
  });
}

// Keep explicit ordering through a drop. A card released over a sibling swaps places.
export function reflowDrop(
  before: CanvasItem[],
  after: CanvasItem[],
  layout: CanvasItem[],
  moved: Set<string>,
) {
  if (!moved.size) return after;
  let next = after;
  for (const frame of after) {
    if (frame.kind !== "frame" || !frame.arrangement || frame.locked || frame.collapsed) continue;
    const previous = before
      .filter((i) => i.group === frame.id)
      .sort((a, b) => a.y - b.y || a.x - b.x);
    const members = after.filter((i) => i.group === frame.id);
    if (!members.length || ![...previous, ...members].some((i) => moved.has(i.id))) continue;
    const order = previous.filter((i) => members.some((m) => m.id === i.id)).map((i) => i.id);
    for (const item of members) {
      if (!moved.has(item.id)) continue;
      const from = order.indexOf(item.id);
      const over = previous.find(
        (i) =>
          !moved.has(i.id) &&
          inside(
            { x: item.x + item.width / 2, y: item.y + item.height / 2, width: 0, height: 0 },
            i,
          ),
      );
      const to = over ? order.indexOf(over.id) : -1;
      if (from < 0) order.splice(to < 0 ? order.length : to, 0, item.id);
      else if (to >= 0) [order[from], order[to]] = [order[to], order[from]];
    }
    const measured = members.map((item) => layout.find((i) => i.id === item.id) ?? item);
    next = arrangeFrame(next, measured, frame, frame.arrangement, frame.columns, order);
  }
  return next;
}

export function guideMove(source: Rect, others: Rect[], delta: Point, zoom: number) {
  function axis(key: "x" | "y", size: "width" | "height") {
    let gap = 5 / zoom,
      shift = delta[key],
      line: number | undefined;
    for (const other of others)
      for (const fraction of [0, 0.5, 1]) {
        const at = other[key] + other[size] * fraction;
        for (const anchor of [0, 0.5, 1]) {
          const diff = at - (source[key] + delta[key] + source[size] * anchor);
          if (Math.abs(diff) < gap) {
            gap = Math.abs(diff);
            shift = delta[key] + diff;
            line = at;
          }
        }
      }
    return { shift, line };
  }
  return { x: axis("x", "width"), y: axis("y", "height") };
}
