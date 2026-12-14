import {
  AlignCenter,
  ClipboardPaste,
  Copy,
  CornerDownLeft,
  Group,
  Hand,
  Image as ImageIcon,
  Layers,
  Lock,
  Maximize,
  MousePointer2,
  Redo2,
  SlidersHorizontal,
  StickyNote,
  Trash2,
  Undo2,
  Ungroup,
  Unlock,
  Unplug,
  Upload,
  X,
} from "lucide-react";
import {
  type KeyboardEvent,
  type PointerEvent,
  useCallback,
  useEffect,
  useLayoutEffect,
  useRef,
  useState,
} from "react";
import { errorMessage } from "@/lib/api";
import {
  bounds,
  CANVAS_LIMIT,
  type CanvasItem,
  canvasObjectCount,
  canvasSelection,
  fitCanvas,
  intersects,
  type Point,
  type Rect,
  toCanvas,
  type Viewport,
  zoomAt,
} from "@/lib/canvas";
import { createCanvasItem, duplicateCanvasItems, groupCanvasItems } from "@/lib/canvas-commands";
import {
  canvasBoardItems,
  canvasReferenceLabel,
  currentVersion,
  generationVersions,
  versionFile,
} from "@/lib/canvas-creative";
import { tidyCanvas } from "@/lib/canvas-layout";
import type { CanvasPresence, CanvasResource } from "@/lib/canvas-resources";
import type { CanvasStore } from "@/lib/canvas-store";
import { cn } from "@/lib/utils";
import { CanvasButton as Button } from "./canvas-button";
import { CanvasConnections } from "./canvas-connections";
import { type CanvasContextCommand, CanvasContextMenu } from "./canvas-context-menu";
import { dropFrame, type FrameEdge, FrameHandles, resizeFrame } from "./canvas-frame";
import { CanvasItemView } from "./canvas-item";
import { CanvasZoom } from "./canvas-zoom";
import { useCanvasClipboard } from "./use-canvas-clipboard";

interface Gesture {
  pointerId: number;
  kind: "pan" | "move" | "resize" | "select";
  start: Point;
  view: Viewport;
  items: CanvasItem[];
  layout: CanvasItem[];
  ids: string[];
  additive: string[];
  edge?: FrameEdge;
  dropIds: Set<string>;
  frames: CanvasItem[];
}

export function CanvasViewport({
  sessionId,
  store,
  items,
  selected,
  onSelect,
  fitVersion,
  focusId,
  focusVersion = 0,
  focusedIds,
  blockedIds = [],
  onReveal,
  visible,
  minimap = false,
  onUse,
  onProperties,
  onUpload,
  onError,
  peers = [],
  onCursor,
  onLayout,
}: {
  sessionId: string;
  store: CanvasStore;
  items: CanvasItem[];
  selected: string[];
  onSelect: (ids: string[]) => void;
  fitVersion: number;
  focusId?: string;
  focusVersion?: number;
  focusedIds?: string[];
  blockedIds?: string[];
  onReveal?: (id: string) => void;
  visible: boolean;
  minimap?: boolean;
  onUse?: (items: CanvasItem[]) => void;
  onProperties?: () => void;
  onUpload?: () => void;
  onError?: (message: string) => void;
  peers?: CanvasResource<CanvasPresence>[];
  onCursor?: (point: Point) => void;
  onLayout?: (items: CanvasItem[]) => void;
}) {
  const root = useRef<HTMLDivElement>(null);
  const [view, setView] = useState<Viewport>({ x: 48, y: 48, zoom: 1 });
  const [viewportSize, setViewportSize] = useState({ width: 0, height: 0 });
  useEffect(() => {
    if (!root.current || typeof ResizeObserver === "undefined") return;
    const observer = new ResizeObserver(([entry]) => {
      if (entry)
        setViewportSize({ width: entry.contentRect.width, height: entry.contentRect.height });
    });
    observer.observe(root.current);
    return () => observer.disconnect();
  }, []);
  const [tool, setTool] = useState<"select" | "hand">("select");
  const [space, setSpace] = useState(false);
  const [editing, setEditing] = useState<string | null>(null);
  const [selectedEdge, setSelectedEdge] = useState<string | null>(null);
  const [preview, setPreview] = useState<CanvasItem[] | null>(null);
  const [dropTargets, setDropTargets] = useState<CanvasItem[]>([]);
  const [marquee, setMarquee] = useState<Rect | null>(null);
  const gesture = useRef<Gesture | null>(null);
  const previewRef = useRef<CanvasItem[] | null>(null);
  const fitRequest = useRef(-1);
  const focused = useRef<string | undefined>(undefined);
  const measurements = useRef(new Map<string, { width: number; height: number }>());
  const [, updateLayout] = useState(0);
  const document = store.getSnapshot().document;
  const autoHeight = useCallback(
    (item: CanvasItem) => {
      const file =
        item.kind === "file"
          ? item
          : item.kind === "generation"
            ? versionFile(document, currentVersion(document, item))
            : undefined;
      return !!file?.file.mime.startsWith("image/");
    },
    [document],
  );
  const measuredItem = useCallback(
    (item: CanvasItem): CanvasItem => {
      const size = measurements.current.get(item.id);
      return autoHeight(item) && size && Math.abs(size.width - item.width) < 1
        ? { ...item, height: size.height }
        : item;
    },
    [autoHeight],
  );
  const layout = useCallback(
    (items: CanvasItem[]) => canvasBoardItems({ ...document, items }).map(measuredItem),
    [document, measuredItem],
  );
  const measureCard = useCallback((id: string, size: { width: number; height: number }) => {
    const before = measurements.current.get(id);
    if (before?.width === size.width && before.height === size.height) return;
    measurements.current.set(id, size);
    updateLayout((value) => value + 1);
  }, []);
  const allDisplayed = layout(preview ?? items);
  const displayed = focusedIds
    ? allDisplayed.filter((item) => focusedIds.includes(item.id))
    : allDisplayed;
  useEffect(() => {
    onLayout?.(allDisplayed);
  }, [allDisplayed, onLayout]);
  useEffect(() => {
    if (selected.length) setSelectedEdge(null);
  }, [selected]);
  const rendered = displayed.filter(
    (item) =>
      !viewportSize.width ||
      !viewportSize.height ||
      selected.includes(item.id) ||
      editing === item.id ||
      (item.x * view.zoom + view.x < viewportSize.width + 300 &&
        (item.x + item.width) * view.zoom + view.x > -300 &&
        item.y * view.zoom + view.y < viewportSize.height + 300 &&
        (item.y + item.height) * view.zoom + view.y > -300),
  );
  const readonly = store.getSnapshot().role === "viewer";
  const [context, setContext] = useState<{ point: Point; world: Point; ids: string[] } | null>(
    null,
  );
  const [contextError, setContextError] = useState("");
  const pointer = useRef<Point | null>(null);
  const clipboard = useCanvasClipboard({
    store,
    sessionId,
    selected,
    onSelect: (ids) => {
      if (ids[0]) onReveal?.(ids[0]);
      onSelect(ids);
    },
    point: () => {
      const size = root.current?.getBoundingClientRect();
      return toCanvas(
        pointer.current ?? { x: (size?.width ?? 0) / 2, y: (size?.height ?? 0) / 2 },
        view,
      );
    },
    onError: (message) => {
      setContextError(message);
      onError?.(message);
    },
  });
  const [arranging, setArranging] = useState(false);
  function fitLayout(layout: CanvasItem[]) {
    const size = root.current?.getBoundingClientRect();
    if (size?.width && size.height) setView(fitCanvas(layout.map(measuredItem), size));
  }
  function revealReference(id: string) {
    const target =
      allDisplayed.find((item) => item.id === id) ??
      allDisplayed.find(
        (item) =>
          item.kind === "generation" &&
          generationVersions(document, item).some((version) => version.file_id === id),
      );
    if (!target) return;
    onReveal?.(target.id);
    onSelect([target.id]);
    setEditing(null);
    fitLayout([target]);
    root.current?.focus({ preventScroll: true });
  }
  function openContext(point: Point, id?: string) {
    finish(true);
    setSpace(false);
    setContextError("");
    const ids = id ? (selected.includes(id) ? selected : [id]) : [];
    onSelect(ids);
    const rect = root.current?.getBoundingClientRect();
    setContext({
      point,
      ids,
      world: toCanvas({ x: point.x - (rect?.left ?? 0), y: point.y - (rect?.top ?? 0) }, view),
    });
  }
  function movementIds(ids: string[]) {
    const positions = new Map(allDisplayed.map((item) => [item.id, item]));
    const included = new Set(ids);
    // Resolve containment once, before movement. Never persist inferred membership.
    for (const id of included) {
      const frame = positions.get(id);
      if (frame?.kind !== "frame" || frame.locked) continue;
      const ancestors = new Set<string>();
      for (let parent = frame.group; parent; parent = positions.get(parent)?.group)
        ancestors.add(parent);
      for (const item of items) {
        if (item.locked || included.has(item.id)) continue;
        if (item.group) {
          if (item.group === id) included.add(item.id);
          continue;
        }
        const rect = positions.get(item.id);
        if (
          rect &&
          !ancestors.has(item.id) &&
          rect.x >= frame.x &&
          rect.y >= frame.y &&
          rect.x + rect.width <= frame.x + frame.width &&
          rect.y + rect.height <= frame.y + frame.height &&
          (item.kind !== "frame" || item.width < frame.width || item.height < frame.height)
        )
          included.add(item.id);
      }
    }
    return items.filter((item) => included.has(item.id) && !item.locked).map((item) => item.id);
  }

  function fitAll() {
    const size = root.current?.getBoundingClientRect();
    if (size?.width && size.height) setView(fitCanvas(displayed, size));
  }
  useLayoutEffect(() => {
    if (!visible || fitRequest.current === fitVersion) return;
    const element = root.current;
    const fitWhenMeasured = () => {
      const size = element?.getBoundingClientRect();
      if (!size?.width || !size.height) return;
      const next = layout(items).filter((item) => !focusedIds || focusedIds.includes(item.id));
      setView(fitCanvas(next, size));
      fitRequest.current = fitVersion;
    };
    fitWhenMeasured();
    const observer =
      typeof ResizeObserver === "undefined" ? null : new ResizeObserver(fitWhenMeasured);
    if (element && fitRequest.current !== fitVersion) observer?.observe(element);
    return () => observer?.disconnect();
  }, [visible, fitVersion, items, layout, focusedIds]);

  useEffect(() => {
    const element = root.current;
    if (!element) return;
    const wheel = (event: WheelEvent) => {
      if ((event.target as HTMLElement).closest("textarea, [data-canvas-control]")) return;
      event.preventDefault();
      const rect = element.getBoundingClientRect();
      const point = { x: event.clientX - rect.left, y: event.clientY - rect.top };
      const multiplier = event.deltaMode === 1 ? 16 : event.deltaMode === 2 ? rect.height : 1;
      setView((view) =>
        event.ctrlKey || event.metaKey
          ? zoomAt(view, view.zoom * Math.exp(-event.deltaY * multiplier * 0.01), point)
          : {
              ...view,
              x: view.x - event.deltaX * multiplier,
              y: view.y - event.deltaY * multiplier,
            },
      );
    };
    element.addEventListener("wheel", wheel, { passive: false });
    return () => element.removeEventListener("wheel", wheel);
  }, []);

  useLayoutEffect(() => {
    const request = `${focusId}:${focusVersion}`;
    if (!visible || !focusId || focused.current === request) return;
    const item = layout(items).find((item) => item.id === focusId);
    const size = root.current?.getBoundingClientRect();
    if (!item || !size?.width || !size.height) return;
    setView(fitCanvas([item], size));
    root.current?.focus({ preventScroll: true });
    focused.current = request;
  }, [focusId, focusVersion, items, visible, layout]);

  function point(event: PointerEvent): Point {
    const rect = root.current?.getBoundingClientRect();
    return { x: event.clientX - (rect?.left ?? 0), y: event.clientY - (rect?.top ?? 0) };
  }
  function start(event: PointerEvent, kind: Gesture["kind"], ids: string[], edge?: FrameEdge) {
    if (event.button !== 0 && event.button !== 1) return;
    if (
      (kind === "move" || kind === "resize") &&
      (readonly || items.find((item) => item.id === ids[0])?.locked) &&
      tool !== "hand" &&
      !space &&
      event.button !== 1
    )
      return;
    event.preventDefault();
    root.current?.focus({ preventScroll: true });
    root.current?.setPointerCapture(event.pointerId);
    const moving = kind === "move" ? movementIds(ids) : ids;
    const movingFrame = items.some((item) => item.kind === "frame" && moving.includes(item.id));
    gesture.current = {
      pointerId: event.pointerId,
      kind: event.button === 1 || tool === "hand" || space ? "pan" : kind,
      start: point(event),
      view,
      items,
      layout: displayed,
      ids: moving,
      edge,
      dropIds: new Set(kind === "move" && !movingFrame ? ids : []),
      frames: displayed.filter((item) => item.kind === "frame" && !item.locked),
      additive: event.shiftKey ? selected : [],
    };
    setEditing(null);
  }
  function move(event: PointerEvent) {
    const current = gesture.current;
    if (!current || current.pointerId !== event.pointerId) return;
    const end = point(event);
    let dx = (end.x - current.start.x) / current.view.zoom;
    let dy = (end.y - current.start.y) / current.view.zoom;
    const primary = current.items.find((item) => item.id === current.ids[0]);
    if (current.kind === "move" && primary && store.getSnapshot().document.settings?.snap) {
      dx = Math.round((primary.x + dx) / 16) * 16 - primary.x;
      dy = Math.round((primary.y + dy) / 16) * 16 - primary.y;
    }
    if (current.kind === "pan") {
      setView({
        ...current.view,
        x: current.view.x + dx * current.view.zoom,
        y: current.view.y + dy * current.view.zoom,
      });
    } else if (current.kind === "select") {
      const origin = toCanvas(current.start, current.view);
      const rect = {
        x: origin.x + Math.min(0, dx),
        y: origin.y + Math.min(0, dy),
        width: Math.abs(dx),
        height: Math.abs(dy),
      };
      setMarquee(rect);
      onSelect([
        ...new Set([
          ...current.additive,
          ...displayed.filter((item) => intersects(item, rect)).map((item) => item.id),
        ]),
      ]);
    } else {
      const targets = new Set<CanvasItem>();
      const next = current.items.map((item) => {
        if (!current.ids.includes(item.id)) return item;
        if (current.kind === "resize") {
          if (current.edge) return resizeFrame(item, current.edge, dx, dy);
          return resizeItem(
            item,
            current.layout.find((rect) => rect.id === item.id) ?? item,
            dx,
            dy,
          );
        }
        const moved = {
          ...item,
          x: Math.max(-100_000, Math.min(100_000, item.x + dx)),
          y: Math.max(-100_000, Math.min(100_000, item.y + dy)),
        };
        if (!current.dropIds.has(item.id) || (item.x === moved.x && item.y === moved.y))
          return moved;
        const target = dropFrame(measuredItem(moved), current.frames);
        if (target) targets.add(target);
        return item.group === target?.id ? moved : { ...moved, group: target?.id };
      });
      if (current.dropIds.size) setDropTargets([...targets]);
      previewRef.current = next;
      setPreview(next);
    }
  }
  function finish(cancelled = false) {
    const current = gesture.current;
    if (!current) return;
    gesture.current = null;
    setDropTargets([]);
    if (!cancelled && previewRef.current) store.edit(previewRef.current);
    if (cancelled && current.kind === "pan") setView(current.view);
    previewRef.current = null;
    setPreview(null);
    setMarquee(null);
    if (root.current?.hasPointerCapture(current.pointerId))
      root.current.releasePointerCapture(current.pointerId);
  }
  function resizeItem(item: CanvasItem, rect: Rect, dx: number, dy: number): CanvasItem {
    if (autoHeight(item)) {
      const delta = Math.abs(dx) >= Math.abs(dy) ? dx : (dy * rect.width) / rect.height;
      return { ...item, width: Math.max(160, Math.min(2400, item.width + delta)) };
    }
    return {
      ...item,
      width: Math.max(160, Math.min(2400, item.width + dx)),
      height: Math.max(120, Math.min(2400, item.height + dy)),
    };
  }
  function keyboard(event: KeyboardEvent, id?: string, edge?: FrameEdge) {
    if (
      (event.target as HTMLElement).closest(
        "textarea, input, select, [contenteditable=true], [data-canvas-control]",
      )
    )
      return;
    const modifier = event.metaKey || event.ctrlKey;
    const targetIds = id && !selected.includes(id) ? [id] : selected;
    const group = canvasSelection(items, targetIds);
    const ids = items.filter((item) => group.has(item.id) && !item.locked).map((item) => item.id);
    if (event.key === "ContextMenu" || (event.shiftKey && event.key === "F10")) {
      event.preventDefault();
      event.stopPropagation();
      const rect = event.currentTarget.getBoundingClientRect();
      openContext(
        { x: rect.left + rect.width / 2, y: rect.top + Math.min(rect.height / 2, 48) },
        id ?? selected[0],
      );
      return;
    }
    const delta = event.shiftKey ? 10 : 1;
    const dx = event.key === "ArrowLeft" ? -delta : event.key === "ArrowRight" ? delta : 0;
    const dy = event.key === "ArrowUp" ? -delta : event.key === "ArrowDown" ? delta : 0;
    if (event.key === "Enter" && id) onSelect([id]);
    else if (event.key === "Escape") {
      finish(true);
      onSelect([]);
      setEditing(null);
      setSpace(false);
    } else if (modifier && event.key.toLowerCase() === "a")
      onSelect(displayed.map((item) => item.id));
    else if (!readonly && modifier && event.key.toLowerCase() === "d" && targetIds.length) {
      try {
        const next = duplicateCanvasItems(store.getSnapshot().document, targetIds);
        store.change(next);
        onSelect(next.items.slice(items.length).map((item) => item.id));
      } catch (error) {
        if (onError) onError(errorMessage(error));
        else setContextError(errorMessage(error));
      }
    } else if (!readonly && modifier && event.key.toLowerCase() === "z") {
      if (event.shiftKey) store.redo();
      else store.undo();
    } else if (!readonly && modifier && event.key.toLowerCase() === "y") store.redo();
    else if (!readonly && (event.key === "Delete" || event.key === "Backspace")) {
      store.edit(items.filter((item) => !ids.includes(item.id)));
      onSelect([]);
    } else if (!readonly && (dx || dy) && ids.length) {
      const resize = (event.target as HTMLElement).hasAttribute("data-resize");
      const affected = resize && id ? [id] : movementIds(targetIds);
      store.edit(
        items.map((item) =>
          !affected.includes(item.id)
            ? item
            : edge
              ? resizeFrame(item, edge, dx, dy)
              : resize
                ? resizeItem(item, displayed.find((rect) => rect.id === item.id) ?? item, dx, dy)
                : {
                    ...item,
                    x: Math.max(-100_000, Math.min(100_000, item.x + dx)),
                    y: Math.max(-100_000, Math.min(100_000, item.y + dy)),
                  },
        ),
      );
    } else if (event.key === " ") setSpace(true);
    else if (!modifier && event.key.toLowerCase() === "h") setTool("hand");
    else if (!modifier && event.key.toLowerCase() === "v") setTool("select");
    else if (event.key === "0") fitAll();
    else return;
    event.preventDefault();
    event.stopPropagation();
  }
  function zoom(value: number) {
    const size = root.current?.getBoundingClientRect();
    setView((view) =>
      zoomAt(view, value, { x: (size?.width ?? 0) / 2, y: (size?.height ?? 0) / 2 }),
    );
  }
  const commands: CanvasContextCommand[][] = [];
  if (context) {
    const state = store.getSnapshot();
    const selection = items.filter((item) => context.ids.includes(item.id));
    const included = canvasSelection(items, context.ids);
    commands.push([
      ...(selection.length
        ? [
            {
              label: "Copy",
              icon: Copy,
              hotkey: "copy" as const,
              action: () => {
                void clipboard.copy(context.ids);
              },
            },
            {
              label: "Copy with upstream workflow",
              icon: Copy,
              action: () => {
                void clipboard.copy(context.ids, true);
              },
            },
          ]
        : []),
      {
        label: "Paste",
        icon: ClipboardPaste,
        hotkey: "paste",
        disabled: readonly,
        action: () => {
          void clipboard.pasteFromMenu(context.world);
        },
      },
    ]);
    if (selection.length) {
      commands.push([
        ...(onUse
          ? [{ label: "Use in message", icon: CornerDownLeft, action: () => onUse(selection) }]
          : []),
        ...(onProperties && selection.length === 1 && selection[0].kind !== "note"
          ? [
              {
                label: "Properties",
                icon: SlidersHorizontal,
                action: onProperties,
              },
            ]
          : []),
        {
          label: "Duplicate",
          icon: Copy,
          hotkey: "duplicate",
          disabled: readonly || canvasObjectCount(items) + included.size > CANVAS_LIMIT,
          action: () => {
            const next = duplicateCanvasItems(store.getSnapshot().document, context.ids);
            store.change(next);
            onSelect(next.items.slice(items.length).map((item) => item.id));
          },
        },
      ]);
      const frames = new Set(
        selection.filter((item) => item.kind === "frame").map((item) => item.id),
      );
      commands.push([
        ...(selection.length > 1
          ? [
              {
                label: "Group in frame",
                icon: Group,
                disabled:
                  readonly ||
                  canvasObjectCount(items) >= CANVAS_LIMIT ||
                  selection.some((item) => item.locked),
                action: () => {
                  const grouped = groupCanvasItems(store.getSnapshot().document, context.ids);
                  store.change(grouped.document);
                  onSelect([grouped.id]);
                },
              },
            ]
          : []),
        ...(frames.size || selection.some((item) => item.group)
          ? [
              {
                label: "Ungroup",
                icon: Ungroup,
                disabled: readonly || selection.some((item) => item.locked),
                action: () => {
                  store.edit(
                    items
                      .filter((item) => !frames.has(item.id))
                      .map((item) =>
                        item.group && (frames.has(item.group) || context.ids.includes(item.id))
                          ? { ...item, group: undefined }
                          : item,
                      ),
                  );
                  onSelect(selection.filter((item) => !frames.has(item.id)).map((item) => item.id));
                },
              },
            ]
          : []),
        {
          label: selection.every((item) => item.locked) ? "Unlock" : "Lock",
          icon: selection.every((item) => item.locked) ? Unlock : Lock,
          disabled: readonly,
          action: () =>
            store.edit(
              items.map((item) =>
                included.has(item.id)
                  ? { ...item, locked: !selection.every((item) => item.locked) }
                  : item,
              ),
            ),
        },
        {
          label: "Remove from canvas",
          icon: Trash2,
          hotkey: "remove",
          destructive: true,
          disabled: readonly || selection.every((item) => item.locked),
          action: () => {
            store.edit(items.filter((item) => !included.has(item.id) || item.locked));
            onSelect([]);
          },
        },
      ]);
      commands.push([
        {
          label: "Fit selection",
          icon: Maximize,
          action: () => fitLayout(items.filter((item) => included.has(item.id))),
        },
      ]);
    } else {
      commands.push(
        (
          [
            { kind: "note", label: "New note", icon: StickyNote },
            { kind: "image", label: "New image step", icon: ImageIcon },
            { kind: "frame", label: "New frame", icon: Layers },
          ] as const
        ).map(({ kind, label, icon }) => ({
          label,
          icon,
          disabled: readonly || canvasObjectCount(items) >= CANVAS_LIMIT,
          preserveFocus: kind !== "frame",
          action: () => {
            const item = createCanvasItem(kind, context.world);
            store.edit([...items, item]);
            onSelect([item.id]);
            if (kind === "note") setEditing(item.id);
          },
        })),
      );
      if (onUpload)
        commands[commands.length - 1].push({
          label: "Upload files…",
          icon: Upload,
          action: onUpload,
          disabled: readonly || canvasObjectCount(items) >= CANVAS_LIMIT,
        });
      commands.push([
        {
          label: "Undo",
          icon: Undo2,
          hotkey: "undo",
          disabled: readonly || !state.canUndo,
          action: store.undo,
        },
        {
          label: "Redo",
          icon: Redo2,
          hotkey: "redo",
          disabled: readonly || !state.canRedo,
          action: store.redo,
        },
      ]);
      commands.push([
        {
          label: "Tidy layout",
          icon: AlignCenter,
          disabled: readonly || arranging || items.length < 2,
          action: () => {
            setArranging(true);
            void tidyCanvas(store, [], displayed)
              .then(fitLayout)
              .catch((error) => onError?.(errorMessage(error)))
              .finally(() => setArranging(false));
          },
        },
        { label: "Fit all", icon: Maximize, disabled: !items.length, action: fitAll },
        {
          label: "Select all",
          icon: MousePointer2,
          disabled: !items.length,
          action: () => onSelect(displayed.map((item) => item.id)),
        },
      ]);
    }
  }
  return (
    <div
      ref={root}
      role="application"
      aria-label="Creative canvas"
      aria-describedby="canvas-navigation-help"
      // biome-ignore lint/a11y/noNoninteractiveTabindex: the canvas application owns keyboard navigation and selection
      tabIndex={0}
      className={cn(
        "relative min-h-0 flex-1 touch-none overflow-hidden bg-muted/40 outline-none focus-visible:ring-2 focus-visible:ring-inset focus-visible:ring-ring",
        (tool === "hand" || space) && "cursor-grab",
      )}
      style={{
        backgroundImage: "radial-gradient(var(--border) 1px, transparent 1px)",
        backgroundSize: `${24 * view.zoom}px ${24 * view.zoom}px`,
        backgroundPosition: `${view.x}px ${view.y}px`,
      }}
      onPointerDown={(event) => {
        if (event.button !== 0 && event.button !== 1) return;
        if ((event.target as HTMLElement).closest("[data-canvas-item], [data-canvas-control]"))
          return;
        if (tool === "select" && !space && !event.shiftKey) {
          onSelect([]);
          setSelectedEdge(null);
        }
        start(event, "select", []);
      }}
      onContextMenu={(event) => {
        const target = event.target as HTMLElement;
        if (
          event.shiftKey ||
          target.closest("textarea, input, [contenteditable=true], [data-canvas-control]")
        )
          return;
        event.preventDefault();
        event.stopPropagation();
        openContext(
          { x: event.clientX, y: event.clientY },
          target.closest("[data-canvas-item]")?.getAttribute("data-canvas-item") ?? undefined,
        );
      }}
      onPointerMove={(event) => {
        pointer.current = point(event);
        move(event);
        onCursor?.(toCanvas(point(event), view));
      }}
      onPointerLeave={() => {
        pointer.current = null;
      }}
      onCopy={clipboard.onCopy}
      onPaste={clipboard.onPaste}
      onPointerUp={() => finish()}
      onPointerCancel={() => finish(true)}
      onLostPointerCapture={() => finish(true)}
      onKeyDown={(event) => keyboard(event)}
      onKeyUp={(event) => event.key === " " && setSpace(false)}
      onBlur={(event) => {
        if (!event.currentTarget.contains(event.relatedTarget)) setSpace(false);
      }}
    >
      {clipboard.notice && (
        <div
          role="status"
          data-canvas-control
          className="absolute bottom-16 left-4 z-20 max-w-[calc(100%-2rem)] rounded border border-border bg-background px-3 py-1.5 text-xs text-muted-foreground shadow-sm"
        >
          {clipboard.notice}
        </div>
      )}
      <div
        className="absolute left-0 top-0 origin-top-left"
        data-canvas-world
        data-zoom={view.zoom}
        style={{ transform: `translate(${view.x}px, ${view.y}px) scale(${view.zoom})` }}
      >
        <CanvasConnections
          document={document}
          displayed={displayed}
          selected={selected}
          selectedEdge={selectedEdge}
          zoom={view.zoom}
          onSelect={(id) => {
            setSelectedEdge(id);
            if (id) onSelect([]);
          }}
        />
        {rendered.map((item) => (
          <CanvasItemView
            key={item.id}
            sessionId={sessionId}
            store={store}
            item={item}
            autoHeight={autoHeight(item)}
            onMeasure={(size) => measureCard(item.id, size)}
            selected={selected.includes(item.id)}
            editing={editing === item.id}
            readonly={readonly}
            onReference={revealReference}
            onEdit={(value) => {
              onSelect([item.id]);
              setEditing(value ? item.id : null);
            }}
            onText={(text) =>
              store.edit(
                items.map((current) =>
                  current.id === item.id && current.kind === "note"
                    ? { ...current, text }
                    : current,
                ),
                `note:${item.id}`,
              )
            }
            onPointerDown={(event) => {
              if (event.button !== 0 && event.button !== 1) return;
              if (event.shiftKey) {
                onSelect(
                  selected.includes(item.id)
                    ? selected.filter((id) => id !== item.id)
                    : [...selected, item.id],
                );
                return;
              }
              const ids = selected.includes(item.id) ? selected : [item.id];
              if (tool !== "hand" && !space && event.button !== 1) onSelect(ids);
              start(event, "move", ids);
            }}
            onResize={(event) => start(event, "resize", [item.id])}
            onKeyDown={(event) => keyboard(event, item.id)}
          />
        ))}
        {dropTargets.map((frame) => (
          <div
            key={frame.id}
            data-frame-target={frame.id}
            className="pointer-events-none absolute z-20 rounded border-solid border-primary bg-primary/10"
            style={{
              left: frame.x,
              top: frame.y,
              width: frame.width,
              height: frame.height,
              borderWidth: 2 / view.zoom,
            }}
          />
        ))}
        {!readonly &&
          rendered.map(
            (item) =>
              item.kind === "frame" &&
              selected.includes(item.id) &&
              !item.locked && (
                <FrameHandles
                  key={item.id}
                  frame={item}
                  zoom={view.zoom}
                  onResize={(event, edge) => start(event, "resize", [item.id], edge)}
                  onKeyDown={(event, edge) => keyboard(event, item.id, edge)}
                />
              ),
          )}
        {peers.flatMap((peer) =>
          displayed
            .filter((item) => peer.value.selected.includes(item.id))
            .map((item) => (
              <div
                key={`${peer.id}:${item.id}`}
                className="pointer-events-none absolute rounded border-2 border-dashed border-teal-500"
                style={{
                  left: item.x - 3,
                  top: item.y - 3,
                  width: item.width + 6,
                  height: item.height + 6,
                }}
              />
            )),
        )}
        {peers.map(
          (peer) =>
            peer.value.cursor && (
              <div
                key={peer.id}
                className="pointer-events-none absolute z-30 origin-top-left text-teal-600"
                style={{
                  left: peer.value.cursor.x,
                  top: peer.value.cursor.y,
                  transform: `scale(${1 / view.zoom})`,
                }}
              >
                <MousePointer2 aria-hidden="true" className="size-4" />
                <span className="rounded bg-card px-1 text-[11px]">
                  {peer.value.username || "Collaborator"}
                </span>
              </div>
            ),
        )}
        {marquee && (
          <div
            className="pointer-events-none absolute border border-primary bg-primary/10"
            style={{
              left: marquee.x,
              top: marquee.y,
              width: marquee.width,
              height: marquee.height,
            }}
          />
        )}
      </div>
      {(() => {
        const edge = document.edges?.find((edge) => edge.id === selectedEdge);
        if (!edge) return null;
        const source = items.find((item) => item.id === edge.source);
        const target = items.find((item) => item.id === edge.target);
        if (!source || !target) return null;
        const blocked =
          readonly ||
          source.locked ||
          target.locked ||
          blockedIds.includes(source.id) ||
          blockedIds.includes(target.id);
        return (
          <section
            data-canvas-control
            aria-label="Selected connection"
            onKeyDown={(event) => {
              if (event.key === "Escape") {
                event.stopPropagation();
                setSelectedEdge(null);
                root.current?.focus();
              }
            }}
            className="absolute left-3 top-3 z-20 max-w-[calc(100%-1.5rem)] rounded border border-border bg-card p-2 text-[11px] shadow-md"
          >
            <div className="flex items-start gap-2">
              <div className="min-w-0 flex-1 break-words">
                <button
                  type="button"
                  className="text-primary hover:underline"
                  onClick={() => revealReference(source.id)}
                >
                  {canvasReferenceLabel(source)}
                </button>
                <span aria-hidden="true"> → </span>
                <button
                  type="button"
                  className="text-primary hover:underline"
                  onClick={() => revealReference(target.id)}
                >
                  {canvasReferenceLabel(target)}
                </button>
                <p className="mt-1 text-[10px] text-muted-foreground">
                  {edge.role?.replaceAll("_", " ") ?? "reference"} ·{" "}
                  {Math.round((edge.strength ?? 1) * 100)}% intent strength
                </p>
              </div>
              <Button
                size="icon-sm"
                variant="ghost"
                aria-label="Close connection details"
                onClick={() => {
                  setSelectedEdge(null);
                  root.current?.focus();
                }}
              >
                <X />
              </Button>
            </div>
            <Button
              size="sm"
              variant="outline"
              className="mt-2"
              disabled={blocked}
              aria-label="Disconnect selected connection"
              onClick={() => {
                store.change({
                  ...document,
                  edges: document.edges?.filter((current) => current.id !== edge.id),
                });
                if (store.getSnapshot().error) onError?.(store.getSnapshot().error as string);
                else setSelectedEdge(null);
              }}
            >
              <Unplug />
              Disconnect
            </Button>
            {blocked && (
              <p className="mt-1 text-[10px] text-muted-foreground">
                Read-only, locked or participating in an active workflow.
              </p>
            )}
          </section>
        );
      })()}
      {context && (
        <CanvasContextMenu
          point={context.point}
          groups={commands}
          onClose={() => setContext(null)}
          restoreFocus={() => root.current?.focus({ preventScroll: true })}
          onError={(error) => {
            if (onError) onError(errorMessage(error));
            else setContextError(errorMessage(error));
          }}
        />
      )}
      {contextError && (
        <p
          role="alert"
          className="absolute left-4 top-4 z-30 max-w-sm rounded-lg border border-destructive/20 bg-card p-3 text-xs text-destructive"
          data-canvas-control
        >
          {contextError}
        </p>
      )}
      {minimap && items.length > 0 && (
        <CanvasMinimap
          items={displayed}
          view={view}
          onCenter={(point) => {
            const size = root.current?.getBoundingClientRect();
            setView({
              ...view,
              x: (size?.width ?? 0) / 2 - point.x * view.zoom,
              y: (size?.height ?? 0) / 2 - point.y * view.zoom,
            });
          }}
        />
      )}
      <div
        data-canvas-control
        className="absolute bottom-3 left-3 flex items-center gap-0.5 rounded border border-border bg-card p-1 shadow-sm"
      >
        <Button
          size="icon-sm"
          variant={tool === "select" ? "secondary" : "ghost"}
          aria-label="Select tool"
          title="Select (V)"
          aria-pressed={tool === "select"}
          onClick={() => setTool("select")}
        >
          <MousePointer2 />
        </Button>
        <Button
          size="icon-sm"
          variant={tool === "hand" ? "secondary" : "ghost"}
          aria-label="Hand tool"
          title="Pan (H or hold Space)"
          aria-pressed={tool === "hand"}
          onClick={() => setTool("hand")}
        >
          <Hand />
        </Button>
      </div>
      <CanvasZoom zoom={view.zoom} onZoom={zoom} onFit={fitAll} />
      <p id="canvas-navigation-help" className="sr-only">
        Drag item headers to move. Shift-click or drag empty space to select multiple items. Use
        arrow keys to move or resize, Shift for larger steps. Hold Space to pan. Scroll to pan;
        Control or Command-scroll to zoom. Delete removes selected items. Control or Command-Z
        undoes. Control or Command-C copies selected cards; Control or Command-V pastes cards from
        any canvas on this service. Right-click for canvas actions, or press Shift-F10.
        Shift-right-click keeps the browser menu.
      </p>
    </div>
  );
}

function CanvasMinimap({
  items,
  view,
  onCenter,
}: {
  items: CanvasItem[];
  view: Viewport;
  onCenter: (point: Point) => void;
}) {
  const rect = bounds(items);
  if (!rect) return null;
  const padding = 40;
  const box = {
    x: rect.x - padding,
    y: rect.y - padding,
    width: rect.width + padding * 2,
    height: rect.height + padding * 2,
  };
  return (
    <button
      data-canvas-control
      type="button"
      aria-label="Canvas minimap; click to navigate"
      title="Click to navigate"
      className="absolute bottom-20 right-4 h-24 w-36 overflow-hidden rounded-lg border border-border bg-card shadow-sm"
      onClick={(event) => {
        const size = event.currentTarget.getBoundingClientRect();
        onCenter({
          x: box.x + ((event.clientX - size.left) / size.width) * box.width,
          y: box.y + ((event.clientY - size.top) / size.height) * box.height,
        });
      }}
    >
      <svg
        viewBox={`${box.x} ${box.y} ${box.width} ${box.height}`}
        preserveAspectRatio="none"
        className="size-full"
        role="img"
        aria-label={`Overview at ${Math.round(view.zoom * 100)} percent`}
      >
        <title>Canvas overview</title>
        {items.map((item) => (
          <rect
            key={item.id}
            x={item.x}
            y={item.y}
            width={item.width}
            height={item.height}
            rx="6"
            fill={item.kind === "frame" ? "none" : "var(--primary)"}
            fillOpacity="0.3"
            stroke="var(--primary)"
            strokeWidth="3"
          />
        ))}
      </svg>
    </button>
  );
}
