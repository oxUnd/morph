import {
  AlignCenter,
  ClipboardPaste,
  Copy,
  Group,
  Hand,
  Image as ImageIcon,
  Layers,
  Lock,
  Maximize,
  MessageCirclePlus,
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
} from "lucide-react";
import {
  type CSSProperties,
  type KeyboardEvent,
  memo,
  type PointerEvent,
  type ReactNode,
  type RefObject,
  useCallback,
  useEffect,
  useLayoutEffect,
  useMemo,
  useRef,
  useState,
} from "react";
import { Button } from "@/components/ui/button";
import { CloseButton } from "@/components/ui/close-button";
import { useMessages, valueLabel } from "@/i18n";
import { errorMessage } from "@/lib/api";
import {
  bounds,
  CANVAS_LIMIT,
  type CanvasDocument,
  type CanvasItem,
  canvasObjectCount,
  canvasSelection,
  containCanvas,
  fitCanvas,
  intersects,
  type Point,
  type Rect,
  revealCanvasRect,
  toCanvas,
  type Viewport,
  zoomAt,
} from "@/lib/canvas";
import { createCanvasItem, duplicateCanvasItems, groupCanvasItems } from "@/lib/canvas-commands";
import { useCanvas } from "@/lib/canvas-context";
import {
  canvasBoardItems,
  canvasLayoutConnections,
  canvasReferenceCard,
  canvasReferenceLabel,
  currentVersion,
  generationVersions,
  versionFile,
} from "@/lib/canvas-creative";
import { frameMembers, guideMove, reflowDrop, visibleLayout } from "@/lib/canvas-frames";
import { tidyCanvas } from "@/lib/canvas-layout";
import type { CanvasPresence, CanvasResource } from "@/lib/canvas-resources";
import type { CanvasStore } from "@/lib/canvas-store";
import { canLinkSelection } from "@/lib/canvas-wiring";
import { cn } from "@/lib/utils";
import { CanvasConnections } from "./canvas-connections";
import { type CanvasContextCommand, CanvasContextMenu } from "./canvas-context-menu";
import { dropFrame, type FrameEdge, FrameHandles, resizeFrame } from "./canvas-frame";
import { CanvasGenerationSheet, hasGenerationSheet } from "./canvas-generation-sheet";
import { CanvasItemView } from "./canvas-item";
import { CanvasNoteViewer } from "./canvas-note-viewer";
import type { ModelCatalog } from "./canvas-reference-limits";
import { CanvasSelectionToolbar } from "./canvas-selection-toolbar";
import { taskActions } from "./canvas-task-actions";
import { SelectionWirePort, useCanvasWires, WirePorts } from "./canvas-wires";
import { adjacentZoom, CanvasZoom } from "./canvas-zoom";
import { useCanvasClipboard } from "./use-canvas-clipboard";
import { useCanvasView } from "./use-canvas-view";

interface Gesture {
  pointerId: number;
  kind: "pan" | "move" | "resize" | "select";
  start: Point;
  lastClient: Point;
  right?: { point: Point; id?: string; dragged: boolean };
  view: Viewport;
  items: CanvasItem[];
  layout: CanvasItem[];
  ids: string[];
  additive: string[];
  edge?: FrameEdge;
  dropIds: Set<string>;
  base: CanvasDocument;
  copy?: CanvasDocument;
  frames: CanvasItem[];
}

// Wheel events have no end marker. Keep a pan through momentum and hit-test changes.
const PAN_IDLE_MS = 180;
const RIGHT_DRAG_PX = 4;
const MAX_HIDDEN_IMAGES = 64;

// Remember only images that entered the measured viewport or its overscan.
// Keep the original document order when drawing so overlapping cards stay put.
function useHiddenImages(
  displayed: CanvasItem[],
  rendered: CanvasItem[],
  isImage: (item: CanvasItem) => boolean,
  enabled: boolean,
) {
  const [recent, setRecent] = useState<string[]>([]);
  const current = new Set(enabled ? rendered.filter(isImage).map((item) => item.id) : []);
  const hidden = new Set<string>();
  if (enabled && recent.length) {
    const available = new Map(displayed.map((item) => [item.id, item]));
    for (const id of recent) {
      if (current.has(id)) continue;
      const item = available.get(id);
      if (item && isImage(item)) hidden.add(id);
      if (hidden.size === MAX_HIDDEN_IMAGES) break;
    }
  }
  const next = [...current, ...hidden];
  useLayoutEffect(() => {
    if (next.length !== recent.length || next.some((id, i) => recent[i] !== id)) setRecent(next);
  });
  return hidden;
}

function scrollableTarget(root: HTMLElement, event: WheelEvent) {
  const horizontal = Math.abs(event.deltaX) > Math.abs(event.deltaY);
  for (const target of event.composedPath()) {
    if (target === root) break;
    if (!(target instanceof HTMLElement)) continue;
    const overflow = horizontal
      ? target.scrollWidth > target.clientWidth + 1
      : target.scrollHeight > target.clientHeight + 1;
    if (!overflow) continue;
    const style = getComputedStyle(target);
    const mode = horizontal ? style.overflowX : style.overflowY;
    if (mode === "auto" || mode === "scroll") return true;
  }
  return false;
}

export interface CanvasFocusRequest {
  id: string;
  center?: boolean;
}

export function CanvasViewport({
  sessionId,
  store,
  items,
  selected,
  onSelect,
  fitVersion,
  focusRequest,
  focusedIds,
  blockedIds = [],
  onReveal,
  visible,
  minimap = false,
  onUse,
  onProperties,
  editorId,
  onEditGeneration,
  onUpload,
  onError,
  peers = [],
  onCursor,
  onDragPreview,
  onLayout,
  selectionToolbar,
  catalog,
  onDepthCreated,
}: {
  sessionId: string;
  store: CanvasStore;
  items: CanvasItem[];
  selected: string[];
  onSelect: (ids: string[]) => void;
  fitVersion: number;
  focusRequest?: CanvasFocusRequest;
  focusedIds?: string[];
  blockedIds?: string[];
  onReveal?: (id: string) => void;
  visible: boolean;
  minimap?: boolean;
  onUse?: (items: CanvasItem[]) => void;
  onProperties?: () => void;
  editorId?: string;
  onEditGeneration?: (id?: string) => void;
  onUpload?: () => void;
  onError?: (message: string) => void;
  peers?: CanvasResource<CanvasPresence>[];
  onDragPreview?: (items: CanvasPresence["drag"]) => void;
  onCursor?: (point: Point) => void;
  selectionToolbar?: ReactNode;
  catalog?: ModelCatalog;
  onDepthCreated?: (id: string) => void;
  onLayout?: (items: CanvasItem[]) => void;
}) {
  const t = useMessages();

  const root = useRef<HTMLDivElement>(null);
  // Keep a real layout box here. With display: contents Chromium can zoom the page
  // before our non-passive wheel listener gets a cancelable pinch event.
  const wheelSurface = useRef<HTMLDivElement>(null);
  const { view, setView, restored } = useCanvasView(sessionId);
  const [viewportSize, setViewportSize] = useState({ width: 0, height: 0 });
  useLayoutEffect(() => {
    if (!root.current || typeof ResizeObserver === "undefined") return;
    const measure = ({ width, height }: DOMRectReadOnly) => {
      setViewportSize((previous) =>
        previous.width === width && previous.height === height ? previous : { width, height },
      );
    };
    measure(root.current.getBoundingClientRect());
    const observer = new ResizeObserver(([entry]) => {
      if (entry) measure(entry.contentRect);
    });
    observer.observe(root.current);
    return () => observer.disconnect();
  }, []);
  const [tool, setTool] = useState<"select" | "hand">("select");
  const [space, setSpace] = useState(false);
  const [panning, setPanning] = useState(false);
  const [editing, setEditing] = useState<string | null>(null);
  const [noteViewer, setNoteViewer] = useState<{ id: string; trigger: HTMLButtonElement } | null>(
    null,
  );
  const viewedNote = noteViewer && items.find((item) => item.id === noteViewer.id);
  useEffect(() => {
    if (!visible || viewedNote?.kind !== "note") setNoteViewer(null);
  }, [visible, viewedNote?.kind]);
  const [selectedEdge, setSelectedEdge] = useState<string | null>(null);
  const [preview, setPreview] = useState<CanvasItem[] | null>(null);
  const [dropTargets, setDropTargets] = useState<CanvasItem[]>([]);
  const [marquee, setMarquee] = useState<Rect | null>(null);
  const gesture = useRef<Gesture | null>(null);
  const suppressContextMenu = useRef(false);
  const previewRef = useRef<CanvasItem[] | null>(null);
  const fitRequest = useRef(restored ? fitVersion : -1);
  const focused = useRef<CanvasFocusRequest>(undefined);
  const [measurements, setMeasurements] = useState(
    () => new Map<string, { width: number; height: number }>(),
  );
  const document = store.getSnapshot().document;
  const mediaType = useMemo(() => {
    // Geometry previews keep the same output even when the card moves.
    const media = new Map<string, string>();
    return (item: CanvasItem) => {
      if (item.kind === "file") return item.file.mime;
      if (item.kind !== "generation") return "";
      const cached = media.get(item.id);
      if (cached !== undefined) return cached;
      const index = store.getOutputIndex();
      const versions = generationVersions(document, item, index);
      const file = versionFile(document, currentVersion(document, item, versions), index);
      const result = file?.file.mime ?? "";
      media.set(item.id, result);
      return result;
    };
  }, [document, store]);
  const autoHeight = useCallback(
    (item: CanvasItem) => /^(image|video)\//.test(mediaType(item)),
    [mediaType],
  );
  const [measured] = useState(() => new WeakMap<CanvasItem, CanvasItem>());
  const measuredItem = useCallback(
    (item: CanvasItem): CanvasItem => {
      const size = measurements.get(item.id);
      if (
        !size ||
        Math.abs(size.width - item.width) >= 1 ||
        size.height === item.height ||
        !autoHeight(item)
      )
        return item;
      const cached = measured.get(item);
      if (cached?.height === size.height) return cached;
      const card = { ...item, height: size.height };
      measured.set(item, card);
      return card;
    },
    [autoHeight, measurements, measured],
  );
  const layout = useCallback(
    (items: CanvasItem[]) => canvasBoardItems({ ...document, items }).map(measuredItem),
    [document, measuredItem],
  );
  const measureCard = useCallback((id: string, size: { width: number; height: number }) => {
    setMeasurements((current) => {
      const before = current.get(id);
      if (before?.width === size.width && before.height === size.height) return current;
      return new Map(current).set(id, size);
    });
  }, []);
  const allDisplayed = useMemo(() => layout(preview ?? items), [layout, preview, items]);
  const readonly = store.getSnapshot().role === "viewer";
  useEffect(() => {
    if (readonly) setEditing(null);
  }, [readonly]);
  const displayed = useMemo(() => {
    const reveal = selected.filter(
      (id) =>
        !allDisplayed.some((item) => item.id === id && item.kind === "frame" && item.collapsed),
    );
    const layout = readonly ? allDisplayed : visibleLayout(allDisplayed, reveal);
    return focusedIds ? layout.filter((item) => focusedIds.includes(item.id)) : layout;
  }, [allDisplayed, selected, readonly, focusedIds]);
  // A side pane can open on pointer down. Keep the gesture's coordinate
  // system stable until release, then reveal the card without changing zoom.
  const previousWidth = useRef(0);
  useLayoutEffect(() => {
    const width = viewportSize.width;
    const before = previousWidth.current;
    if (gesture.current && width < before) return;
    previousWidth.current = visible ? width : 0;
    if (!visible || !width || width >= before || selected.length !== 1) return;
    const item = displayed.find((candidate) => candidate.id === selected[0]);
    if (!item) return;
    const padding = 16;
    const left = view.x + item.x * view.zoom;
    const right = left + item.width * view.zoom;
    const shift = right + padding - width;
    if (shift > 0 && right <= before && left - shift >= padding)
      setView((current) => ({ ...current, x: current.x - shift }));
  });
  const [guides, setGuides] = useState<{ x?: number; y?: number }>({});
  const [wiringError, setWiringError] = useState("");
  const wires = useCanvasWires(
    store,
    view,
    displayed,
    selected,
    blockedIds,
    onSelect,
    activate,
    onError ?? setWiringError,
    () => root.current?.focus({ preventScroll: true }),
    catalog,
    onDepthCreated,
  );
  const shots = new Map<string, number>();
  for (const frame of allDisplayed)
    if (frame.kind === "frame" && frame.arrangement === "storyboard")
      frameMembers(frame, allDisplayed).forEach((i, n) => {
        shots.set(i.id, n + 1);
      });
  useEffect(() => {
    onLayout?.(allDisplayed);
  }, [allDisplayed, onLayout]);
  useEffect(() => {
    if (selected.length) setSelectedEdge(null);
  }, [selected]);
  const measuredViewport = viewportSize.width > 0 && viewportSize.height > 0;
  const rendered = displayed.filter(
    (item) =>
      (!measuredViewport && typeof ResizeObserver === "undefined") ||
      selected.includes(item.id) ||
      editing === item.id ||
      (measuredViewport &&
        item.x * view.zoom + view.x < viewportSize.width + 300 &&
        (item.x + item.width) * view.zoom + view.x > -300 &&
        item.y * view.zoom + view.y < viewportSize.height + 300 &&
        (item.y + item.height) * view.zoom + view.y > -300),
  );

  const cacheImages = !!useCanvas()?.imageCache;
  const hiddenImages = useHiddenImages(
    displayed,
    rendered,
    (item) => mediaType(item).startsWith("image/"),
    cacheImages && measuredViewport,
  );
  const visibleCards = new Set(rendered);
  const mounted = hiddenImages.size
    ? displayed.filter((item) => visibleCards.has(item) || hiddenImages.has(item.id))
    : rendered;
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
    const target = canvasReferenceCard(document, id, allDisplayed);
    if (!target) return;
    onReveal?.(target.id);
    onSelect([target.id]);
    setEditing(null);
    const size = root.current?.getBoundingClientRect();
    if (size?.width && size.height) setView((current) => revealCanvasRect(current, target, size));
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
      const next = (readonly ? layout(items) : visibleLayout(layout(items))).filter(
        (item) => !focusedIds || focusedIds.includes(item.id),
      );
      if (fitRequest.current === -1) setView(fitCanvas(next, size, 1));
      else setView((current) => containCanvas(current, next, size));
      fitRequest.current = fitVersion;
    };
    fitWhenMeasured();
    const observer =
      typeof ResizeObserver === "undefined" ? null : new ResizeObserver(fitWhenMeasured);
    if (element && fitRequest.current !== fitVersion) observer?.observe(element);
    return () => observer?.disconnect();
  }, [visible, fitVersion, items, layout, focusedIds, readonly, setView]);

  useEffect(() => {
    const element = root.current;
    const surface = wheelSurface.current;
    if (!element || !surface || !visible) return;
    let lastPan = -Infinity;
    // WebKit reports cumulative pinch scale separately from Chromium's Ctrl-wheel.
    let pinch: { anchor: Point; scale: number } | null = null;
    const startPinch = (event: Event) => {
      pinch = null;
      if (!event.composedPath().includes(surface)) return;
      event.preventDefault();
      const bounds = element.getBoundingClientRect();
      const { clientX, clientY } = event as MouseEvent;
      const inside =
        clientX >= bounds.left &&
        clientX <= bounds.left + bounds.width &&
        clientY >= bounds.top &&
        clientY <= bounds.top + bounds.height;
      pinch = {
        anchor: inside
          ? { x: clientX - bounds.left, y: clientY - bounds.top }
          : { x: bounds.width / 2, y: bounds.height / 2 },
        scale: 1,
      };
      lastPan = -Infinity;
    };
    const changePinch = (event: Event) => {
      if (!pinch) return;
      event.preventDefault();
      const { scale } = event as Event & { scale: number };
      if (!Number.isFinite(scale) || scale <= 0 || scale === pinch.scale) return;
      const { anchor } = pinch;
      const factor = scale / pinch.scale;
      pinch.scale = scale;
      setView((view) => zoomAt(view, view.zoom * factor, anchor));
    };
    const endPinch = (event: Event) => {
      if (pinch) event.preventDefault();
      pinch = null;
    };
    const resetPinch = () => {
      pinch = null;
    };
    const zoomKey = (event: globalThis.KeyboardEvent) => {
      if (event.altKey || event.isComposing || !(event.metaKey || event.ctrlKey)) return;
      const direction =
        event.key === "+" || event.key === "=" ? "in" : event.key === "-" ? "out" : null;
      if (!direction && event.key !== "0") return;
      event.preventDefault();
      event.stopPropagation();
      const rect = element.getBoundingClientRect();
      const center = { x: rect.width / 2, y: rect.height / 2 };
      setView((view) =>
        zoomAt(view, direction ? (adjacentZoom(view.zoom, direction) ?? view.zoom) : 1, center),
      );
    };
    const wheel = (event: WheelEvent) => {
      if (pinch) {
        if (event.cancelable) event.preventDefault();
        return;
      }
      const zoom = event.ctrlKey || event.metaKey;
      if (!zoom && (event.target as Element).closest("[data-generation-sheet]")) return;
      const now = performance.now();
      if (!zoom && now - lastPan > PAN_IDLE_MS && scrollableTarget(surface, event)) return;
      lastPan = zoom ? -Infinity : now;
      if (event.cancelable) event.preventDefault();
      const rect = element.getBoundingClientRect();
      const point = { x: event.clientX - rect.left, y: event.clientY - rect.top };
      const multiplier = event.deltaMode === 1 ? 16 : event.deltaMode === 2 ? rect.height : 1;
      setView((view) =>
        zoom
          ? zoomAt(view, view.zoom * Math.exp(-event.deltaY * multiplier * 0.01), point)
          : {
              ...view,
              x: view.x - event.deltaX * multiplier,
              y: view.y - event.deltaY * multiplier,
            },
      );
    };
    const capture = { capture: true, passive: false };
    surface.addEventListener("wheel", wheel, capture);
    surface.addEventListener("keydown", zoomKey, capture);
    window.addEventListener("gesturestart", startPinch, capture);
    window.addEventListener("gesturechange", changePinch, capture);
    window.addEventListener("gestureend", endPinch, capture);
    window.addEventListener("blur", resetPinch);
    return () => {
      surface.removeEventListener("wheel", wheel, true);
      surface.removeEventListener("keydown", zoomKey, true);
      window.removeEventListener("gesturestart", startPinch, true);
      window.removeEventListener("gesturechange", changePinch, true);
      window.removeEventListener("gestureend", endPinch, true);
      window.removeEventListener("blur", resetPinch);
    };
  }, [visible, setView]);

  useLayoutEffect(() => {
    if (!visible || !focusRequest || focused.current === focusRequest) return;
    const item = allDisplayed.find((item) => item.id === focusRequest.id);
    const size = root.current?.getBoundingClientRect();
    if (!item || !size?.width || !size.height) return;
    if (editorId === focusRequest.id) {
      const available = { width: size.width, height: Math.max(size.height / 2, size.height - 290) };
      setView((current) => containCanvas(current, [item], available));
    } else {
      setView((current) => {
        if (!focusRequest.center) return revealCanvasRect(current, item, size);
        // Keep the title below the collapsed workflow bar on oversized cards.
        const { zoom } = current;
        return {
          zoom,
          x: Math.max(0, (size.width - item.width * zoom) / 2) - item.x * zoom,
          y: Math.max(48, (size.height - item.height * zoom) / 2) - item.y * zoom,
        };
      });
      root.current?.focus({ preventScroll: true });
    }
    focused.current = focusRequest;
  }, [focusRequest, allDisplayed, visible, setView, editorId]);

  function activate(id: string) {
    const item = store.getSnapshot().document.items.find((item) => item.id === id);
    if (onEditGeneration && item && hasGenerationSheet(item)) onEditGeneration(id);
    else onSelect([id]);
  }
  function point(event: PointerEvent): Point {
    const rect = root.current?.getBoundingClientRect();
    return { x: event.clientX - (rect?.left ?? 0), y: event.clientY - (rect?.top ?? 0) };
  }
  function startRightPan(event: PointerEvent) {
    suppressContextMenu.current = false;
    if (
      event.button !== 2 ||
      event.shiftKey ||
      (event.pointerType && event.pointerType !== "mouse") ||
      gesture.current ||
      wires.active()
    )
      return;
    const target = event.target as Element;
    if (target !== event.currentTarget && !target.closest("[data-canvas-world]")) return;
    // Card faces are buttons too. Leave links, editors and action buttons to their own handlers.
    if (
      target.closest(
        "a, input, textarea, select, summary, [contenteditable=true], [role=textbox], button:not([data-canvas-pan])",
      )
    )
      return;
    // Browsers dispatch contextmenu on either press or release. Decide once
    // on pointerup, using the original card even after pointer capture.
    suppressContextMenu.current = true;
    event.stopPropagation();
    start(event, "pan", []);
  }
  function start(event: PointerEvent, kind: Gesture["kind"], ids: string[], edge?: FrameEdge) {
    if (kind !== "pan" && event.button !== 0 && event.button !== 1) return;
    if (
      (kind === "move" || kind === "resize") &&
      (readonly || items.find((item) => item.id === ids[0])?.locked) &&
      tool !== "hand" &&
      !space &&
      event.button !== 1
    )
      return;
    event.preventDefault();
    if (kind !== "pan" || !editing) root.current?.focus({ preventScroll: true });
    root.current?.setPointerCapture(event.pointerId);
    let moving = kind === "move" ? movementIds(ids) : ids;
    let copy: CanvasDocument | undefined;
    if (kind === "move" && event.altKey && tool !== "hand" && !space && event.button === 0) {
      try {
        copy = duplicateCanvasItems(document, moving);
        const originals = items.filter((item) => moving.includes(item.id));
        const copies = copy.items.slice(items.length);
        copies.forEach((item, index) => {
          item.x = originals[index].x;
          item.y = originals[index].y;
        });
        moving = copies.map((i) => i.id);
      } catch (error) {
        (onError ?? setContextError)(errorMessage(error));
        return;
      }
    }
    const movingFrame = (copy?.items ?? items).some(
      (item) => item.kind === "frame" && moving.includes(item.id),
    );
    gesture.current = {
      pointerId: event.pointerId,
      kind: event.button === 1 || tool === "hand" || space ? "pan" : kind,
      start: point(event),
      lastClient: { x: event.clientX, y: event.clientY },
      view,
      base: document,
      copy,
      items: copy?.items ?? items,
      layout: copy ? layout(copy.items) : displayed,
      ids: moving,
      edge,
      dropIds: new Set(kind === "move" && !movingFrame ? moving : []),
      frames: displayed.filter((item) => item.kind === "frame" && !item.locked && !item.collapsed),
      additive: event.shiftKey ? selected : [],
    };
    if (event.button === 2) {
      gesture.current.right = {
        point: gesture.current.lastClient,
        id: (event.target as Element).closest<HTMLElement>("[data-canvas-item]")?.dataset
          .canvasItem,
        dragged: false,
      };
    } else setEditing(null);
  }
  function move(event: PointerEvent) {
    const current = gesture.current;
    if (!current || current.pointerId !== event.pointerId) return;
    current.lastClient = { x: event.clientX, y: event.clientY };
    if (current.right && !current.right.dragged) {
      const { x, y } = current.right.point;
      if (Math.hypot(event.clientX - x, event.clientY - y) < RIGHT_DRAG_PX) return;
      current.right.dragged = true;
      setPanning(true);
    }
    const end = point(event);
    let dx = (end.x - current.start.x) / current.view.zoom;
    let dy = (end.y - current.start.y) / current.view.zoom;
    const primary = current.items.find((item) => item.id === current.ids[0]);
    if (
      current.kind === "move" &&
      primary &&
      !event.altKey &&
      store.getSnapshot().document.settings?.snap
    ) {
      dx = Math.round((primary.x + dx) / 16) * 16 - primary.x;
      dy = Math.round((primary.y + dy) / 16) * 16 - primary.y;
    }
    if (current.kind === "move" && !event.altKey && !store.getSnapshot().document.settings?.snap) {
      const moving = bounds(current.layout.filter((i) => current.ids.includes(i.id)));
      if (moving) {
        const guides = guideMove(
          moving,
          current.layout.filter((i) => !current.ids.includes(i.id)),
          { x: dx, y: dy },
          current.view.zoom,
        );
        dx = guides.x.shift;
        dy = guides.y.shift;
        setGuides({ x: guides.x.line, y: guides.y.line });
      }
    } else setGuides({});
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
      onDragPreview?.(
        next
          .filter((item) => current.ids.includes(item.id))
          .slice(0, 300)
          .map(({ id, x, y, width, height }) => ({ id, x, y, width, height })),
      );
      previewRef.current = next;
      setPreview(next);
    }
  }
  function finish(cancelled = false) {
    if (wires.active()) wires.cancel();
    const current = gesture.current;
    if (!current) return;
    setGuides({});
    gesture.current = null;
    setDropTargets([]);
    if (!cancelled && previewRef.current) {
      try {
        const next = previewRef.current;
        const changed =
          current.kind === "move"
            ? reflowDrop(current.items, next, layout(next), current.dropIds)
            : next;
        store.applyGesture(current.base, { ...(current.copy ?? current.base), items: changed });
        if (current.copy) onSelect(current.ids);
      } catch (error) {
        (onError ?? setContextError)(errorMessage(error));
      }
    }
    if (current.kind === "pan") {
      setPanning(false);
      if (cancelled) setView(current.view);
    }
    if (previewRef.current) onDragPreview?.(undefined);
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
    if (!modifier && event.key.toLowerCase() === "f" && targetIds.length)
      fitLayout(displayed.filter((i) => group.has(i.id)));
    else if (!readonly && modifier && event.key.toLowerCase() === "g" && targetIds.length) {
      try {
        const chosen = items.filter((i) => targetIds.includes(i.id));
        if (chosen.some((i) => i.locked)) throw new Error(t("canvas.unlockTheSelectionFirst"));
        if (event.shiftKey) {
          const frames = new Set(chosen.filter((i) => i.kind === "frame").map((i) => i.id));
          store.edit(
            items
              .filter((i) => !frames.has(i.id))
              .map((i) => (targetIds.includes(i.id) ? { ...i, group: undefined } : i)),
          );
          onSelect(chosen.filter((i) => i.kind !== "frame").map((i) => i.id));
        } else {
          const grouped = groupCanvasItems(document, targetIds);
          store.change(grouped.document);
          onSelect([grouped.id]);
        }
      } catch (error) {
        (onError ?? setContextError)(errorMessage(error));
      }
    } else if (event.key === "Enter" && id) activate(id);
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
              label: t("common.copy"),
              icon: Copy,
              hotkey: "copy" as const,
              action: () => {
                void clipboard.copy(context.ids);
              },
            },
            {
              label: t("canvas.copyWithUpstreamWorkflow"),
              icon: Copy,
              action: () => {
                void clipboard.copy(context.ids, true);
              },
            },
          ]
        : []),
      {
        label: t("common.paste"),
        icon: ClipboardPaste,
        hotkey: "paste",
        disabled: readonly,
        action: () => {
          void clipboard.pasteFromMenu(context.world);
        },
      },
    ]);
    if (selection.length) {
      const tasks = readonly ? [] : taskActions(store, selection, blockedIds, activate);
      if (tasks.length) commands.push(tasks);
      commands.push([
        ...(onUse
          ? [
              {
                label: t("canvas.useInMessage"),
                icon: MessageCirclePlus,
                action: () => onUse(selection),
              },
            ]
          : []),
        ...(onProperties && selection.length === 1 && selection[0].kind !== "note"
          ? [
              {
                label: t("common.properties"),
                icon: SlidersHorizontal,
                action: onProperties,
              },
            ]
          : []),
        {
          label: t("common.duplicate"),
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
                label: t("canvas.groupInFrame"),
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
                label: t("common.ungroup"),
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
          label: selection.every((item) => item.locked) ? t("common.unlock") : t("common.lock"),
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
          label: t("canvas.removeFromCanvas"),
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
          label: t("common.fitSelection"),
          icon: Maximize,
          action: () => fitLayout(items.filter((item) => included.has(item.id))),
        },
      ]);
    } else {
      commands.push(
        (
          [
            { kind: "note", label: t("common.newNote"), icon: StickyNote },
            { kind: "image", label: t("canvas.newImageStep"), icon: ImageIcon },
            { kind: "frame", label: t("common.newFrame"), icon: Layers },
          ] as const
        ).map(({ kind, label, icon }) => ({
          label,
          icon,
          disabled: readonly || canvasObjectCount(items) >= CANVAS_LIMIT,
          preserveFocus: kind !== "frame",
          action: () => {
            const item = createCanvasItem(kind, context.world);
            store.edit([...items, item]);
            activate(item.id);
            if (kind === "note") setEditing(item.id);
          },
        })),
      );
      if (!readonly)
        commands[commands.length - 1].push(
          ...taskActions(store, [], blockedIds, activate, context.world),
        );
      if (onUpload)
        commands[commands.length - 1].push({
          label: t("common.uploadFilesProgress"),
          icon: Upload,
          action: onUpload,
          disabled: readonly || canvasObjectCount(items) >= CANVAS_LIMIT,
        });
      commands.push([
        {
          label: t("common.undo"),
          icon: Undo2,
          hotkey: "undo",
          disabled: readonly || !state.canUndo,
          action: store.undo,
        },
        {
          label: t("common.redo"),
          icon: Redo2,
          hotkey: "redo",
          disabled: readonly || !state.canRedo,
          action: store.redo,
        },
      ]);
      commands.push([
        {
          label: t("common.tidyLayout"),
          icon: AlignCenter,
          disabled: readonly || arranging || items.length < 2,
          action: () => {
            setArranging(true);
            void tidyCanvas(store, [], displayed)
              .then((next) => {
                const size = root.current?.getBoundingClientRect();
                if (size?.width && size.height)
                  setView((current) => containCanvas(current, layout(next), size));
              })
              .catch((error) => onError?.(errorMessage(error)))
              .finally(() => setArranging(false));
          },
        },
        { label: t("common.fitAll"), icon: Maximize, disabled: !items.length, action: fitAll },
        {
          label: t("common.selectAll"),
          icon: MousePointer2,
          disabled: !items.length,
          action: () => onSelect(displayed.map((item) => item.id)),
        },
      ]);
    }
  }
  // Cards keep stable props while the camera moves. Events still need the
  // latest selection, tool and coordinate transform from the committed view.
  const actions: CardActions = {
    begin: wires.begin,
    measure: measureCard,
    editGeneration: onEditGeneration,
    viewNote: (id, trigger) => {
      onSelect([id]);
      setNoteViewer({ id, trigger });
    },
    edit: (id, editing) => {
      onSelect([id]);
      setEditing(editing ? id : null);
    },
    pointer: (event, id) => {
      if (event.button !== 0 && event.button !== 1) return;
      if (event.shiftKey) {
        onSelect(selected.includes(id) ? selected.filter((key) => key !== id) : [...selected, id]);
        return;
      }
      const ids = selected.includes(id) ? selected : [id];
      if (tool !== "hand" && !space && event.button !== 1) onSelect(ids);
      start(event, "move", ids);
    },
    resize: (event, id) => start(event, "resize", [id]),
    keyboard,
  };
  const cardActions = useRef(actions);
  useLayoutEffect(() => {
    cardActions.current = actions;
  });
  const picked = selected.length ? displayed.filter((item) => selected.includes(item.id)) : [];
  const box = bounds(picked);
  const groupPort =
    !readonly &&
    selectionToolbar !== false &&
    picked.length === selected.length &&
    canLinkSelection(picked, blockedIds);
  const surface = (
    <div
      ref={root}
      role="application"
      aria-label={t("canvas.creativeCanvas")}
      aria-describedby="canvas-navigation-help"
      // biome-ignore lint/a11y/noNoninteractiveTabindex: the canvas application owns keyboard navigation and selection
      tabIndex={0}
      className={cn(
        "relative min-h-0 flex-1 touch-none overflow-hidden overscroll-contain bg-muted/40 focus-visible:-outline-offset-1",
        panning ? "cursor-grabbing" : (tool === "hand" || space) && "cursor-grab",
      )}
      style={{
        backgroundImage: "radial-gradient(var(--border) 1px, transparent 1px)",
        backgroundSize: `${24 * view.zoom}px ${24 * view.zoom}px`,
        backgroundPosition: `${view.x}px ${view.y}px`,
      }}
      onPointerDownCapture={startRightPan}
      onPointerDown={(event) => {
        if (event.button !== 0 && event.button !== 1) return;
        if ((event.target as HTMLElement).closest("[data-canvas-item], [data-canvas-control]"))
          return;
        if (tool === "select" && !space && !event.shiftKey) {
          onSelect([]);
          setSelectedEdge(null);
        }
        if (editorId) onEditGeneration?.();
        start(event, "select", []);
      }}
      onDoubleClick={(event) => {
        if (
          readonly ||
          tool === "hand" ||
          (event.target as HTMLElement).closest(
            "[data-canvas-item],[data-canvas-control],[data-resize]",
          )
        )
          return;
        openContext({ x: event.clientX, y: event.clientY });
      }}
      onContextMenu={(event) => {
        if (suppressContextMenu.current) {
          suppressContextMenu.current = false;
          event.preventDefault();
          event.stopPropagation();
          return;
        }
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
        if (!wires.update(event, point(event))) move(event);
        onCursor?.(toCanvas(point(event), view));
      }}
      onPointerLeave={() => {
        pointer.current = null;
      }}
      onCopy={clipboard.onCopy}
      onPaste={clipboard.onPaste}
      onPointerUp={(event) => {
        if (wires.update(event, point(event), true)) return;
        const current = gesture.current;
        if (!current || current.pointerId !== event.pointerId) return;
        // A quick release can arrive before the last pointermove, or without one.
        if (
          (current.kind === "move" || current.right) &&
          (current.lastClient.x !== event.clientX || current.lastClient.y !== event.clientY)
        )
          move(event);
        const tap =
          current.ids.length === 1 &&
          !current.copy &&
          event.button === 0 &&
          !space &&
          ((current.kind === "move" && !previewRef.current) ||
            (current.kind === "pan" &&
              Math.hypot(point(event).x - current.start.x, point(event).y - current.start.y) < 3));
        finish();
        if (current.right && !current.right.dragged) {
          openContext(current.right.point, current.right.id);
        } else if (tap && onEditGeneration) {
          const item = items.find((item) => item.id === current.ids[0]);
          if (item && hasGenerationSheet(item)) onEditGeneration(item.id);
        }
      }}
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
        style={
          {
            transform: `translate(${view.x}px, ${view.y}px) scale(${view.zoom})`,
            "--canvas-port-scale": 1 / view.zoom,
          } as CSSProperties
        }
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
        {!readonly &&
          selectedEdge &&
          canvasLayoutConnections(document, displayed)
            .filter(
              (c) =>
                c.id === selectedEdge &&
                !c.source.locked &&
                !c.target.locked &&
                !blockedIds.includes(c.source.id) &&
                !blockedIds.includes(c.target.id),
            )
            .flatMap((c) =>
              ([true, false] as const).map((reverse) => (
                <button
                  type="button"
                  data-canvas-control
                  key={String(reverse)}
                  aria-label={reverse ? t("canvas.reconnectSource") : t("canvas.reconnectTarget")}
                  className="absolute z-20 size-3 touch-none cursor-crosshair hover:bg-accent rounded-full border-2 border-primary bg-card ring-2 ring-background"
                  style={{
                    left: reverse ? c.x : c.endX,
                    top: reverse ? c.y : c.endY,
                    transform: `translate(-50%,-50%) scale(${1 / view.zoom})`,
                  }}
                  onPointerDown={(event) =>
                    wires.begin(
                      event,
                      reverse ? c.target : c.source,
                      reverse,
                      c.id,
                      reverse ? { x: c.endX, y: c.endY } : { x: c.x, y: c.y },
                    )
                  }
                />
              )),
            )}
        {mounted.map((item) => {
          const card = (
            <ViewportCard
              key={item.id}
              item={item}
              document={document}
              sessionId={sessionId}
              store={store}
              readonly={readonly}
              editor={
                onEditGeneration && hasGenerationSheet(item) ? editorId === item.id : undefined
              }
              shot={shots.get(item.id)}
              blocked={blockedIds.includes(item.id)}
              wiring={!!wires.line}
              groupPort={groupPort && selected.includes(item.id)}
              autoHeight={autoHeight(item)}
              selected={selected.includes(item.id)}
              editing={editing === item.id}
              actions={cardActions}
            />
          );
          if (!cacheImages || !mediaType(item).startsWith("image/")) return card;
          return (
            <div key={item.id} style={{ display: hiddenImages.has(item.id) ? "none" : "contents" }}>
              {card}
            </div>
          );
        })}
        {guides.x !== undefined && (
          <div
            data-snap-guide="x"
            className="pointer-events-none absolute z-30 bg-primary"
            style={{
              left: guides.x,
              top: -view.y / view.zoom,
              width: 1 / view.zoom,
              height: viewportSize.height / view.zoom,
            }}
          />
        )}
        {guides.y !== undefined && (
          <div
            data-snap-guide="y"
            className="pointer-events-none absolute z-30 bg-primary"
            style={{
              top: guides.y,
              left: -view.x / view.zoom,
              height: 1 / view.zoom,
              width: viewportSize.width / view.zoom,
            }}
          />
        )}
        {wires.line && (
          <svg
            width="1"
            height="1"
            aria-hidden="true"
            className="pointer-events-none absolute z-30 overflow-visible"
          >
            <line
              x1={wires.line.from.x}
              y1={wires.line.from.y}
              x2={wires.line.to.x}
              y2={wires.line.to.y}
              stroke={wires.line.invalid ? "var(--destructive)" : "var(--primary)"}
              strokeWidth={2 / view.zoom}
              strokeDasharray={6 / view.zoom}
            />
          </svg>
        )}
        {wires.line &&
          displayed
            .filter((i) => i.id === wires.line?.hit)
            .map((i) => (
              <div
                key={i.id}
                className="pointer-events-none absolute z-20 rounded"
                style={{
                  left: i.x,
                  top: i.y,
                  width: i.width,
                  height: i.height,
                  outline: `${2 / view.zoom}px solid var(--${wires.line?.invalid ? "destructive" : "primary"})`,
                }}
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
              !item.collapsed &&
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
        {peers.flatMap(
          (peer) =>
            peer.value.drag?.map((rect) => (
              <div
                aria-hidden="true"
                key={`preview:${peer.id}:${rect.id}`}
                className="pointer-events-none absolute z-20 rounded-lg border-2 border-primary bg-primary/10"
                style={{
                  left: rect.x,
                  top: rect.y,
                  width: rect.width,
                  height: rect.height,
                  borderWidth: 2 / view.zoom,
                }}
              />
            )) ?? [],
        )}
        {peers.flatMap((peer) =>
          displayed
            .filter((item) => peer.value.selected.includes(item.id))
            .map((item) => (
              <div
                key={`${peer.id}:${item.id}`}
                className="pointer-events-none absolute rounded border-2 border-dashed border-primary"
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
                className="pointer-events-none absolute z-30 origin-top-left text-primary"
                style={{
                  left: peer.value.cursor.x,
                  top: peer.value.cursor.y,
                  transform: `scale(${1 / view.zoom})`,
                }}
              >
                <MousePointer2 aria-hidden="true" className="size-4" />
                <span className="rounded bg-card px-1 text-caption">
                  {peer.value.username || t("common.collaborator")}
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
      {groupPort && box && !preview && !marquee && (
        <SelectionWirePort selection={picked} box={box} view={view} wires={wires} />
      )}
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
            aria-label={t("canvas.selectedConnection")}
            onKeyDown={(event) => {
              if (event.key === "Escape") {
                event.stopPropagation();
                setSelectedEdge(null);
                root.current?.focus();
              }
            }}
            className="absolute left-3 top-3 z-20 max-w-[calc(100%-1.5rem)] rounded border border-border bg-card p-2 text-caption shadow-md"
          >
            <div className="flex items-start gap-2">
              <div className="min-w-0 flex-1 break-words">
                <Button
                  size="inline"
                  variant="link"
                  type="button"
                  onClick={() => revealReference(source.id)}
                >
                  {canvasReferenceLabel(source)}
                </Button>
                <span aria-hidden="true"> → </span>
                <Button
                  size="inline"
                  variant="link"
                  type="button"
                  onClick={() => revealReference(target.id)}
                >
                  {canvasReferenceLabel(target)}
                </Button>
                <p className="mt-1 text-caption text-muted-foreground">
                  {valueLabel(edge.role ?? "reference")} · {Math.round((edge.strength ?? 1) * 100)}
                  {t("canvas.intentStrength")}
                </p>
              </div>
              <CloseButton
                size="icon-xs"
                aria-label={t("canvas.closeConnectionDetails")}
                onClick={() => {
                  setSelectedEdge(null);
                  root.current?.focus();
                }}
              />
            </div>
            <Button
              size="xs"
              variant="outline"
              className="mt-2"
              disabled={blocked}
              aria-label={t("canvas.disconnectSelectedConnection")}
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
              {t("common.disconnect")}
            </Button>
            {!blocked && (
              <div className="mt-1 flex flex-wrap gap-1">
                <Button
                  size="xs"
                  variant="outline"
                  className="touch-none cursor-crosshair"
                  onPointerDown={(e) => wires.begin(e, target, true, edge.id)}
                >
                  {t("canvas.dragNewSource")}
                </Button>
                <Button
                  size="xs"
                  variant="outline"
                  className="touch-none cursor-crosshair"
                  onPointerDown={(e) => wires.begin(e, source, false, edge.id)}
                >
                  {t("canvas.dragNewTarget")}
                </Button>
                {edge.type !== "file" && (
                  <Button
                    size="xs"
                    variant="outline"
                    onClick={(e) =>
                      wires.setMenu({
                        ids: [source.id],
                        insert: edge.id,
                        point: { x: e.clientX, y: e.clientY },
                        world: {
                          x: (source.x + target.x) / 2,
                          y:
                            (source.y + target.y) / 2 + Math.max(source.height, target.height) + 32,
                        },
                      })
                    }
                  >
                    {t("common.insertStep")}
                  </Button>
                )}
              </div>
            )}
            {blocked && (
              <p className="mt-1 text-caption text-muted-foreground">
                {t("canvas.readOnlyLockedOrParticipatingInAnActive")}
              </p>
            )}
          </section>
        );
      })()}
      {wires.menuView}
      {wiringError && (
        <Button
          size="xs"
          variant="ghost"
          type="button"
          data-canvas-control
          className="absolute left-2 top-12 z-40 h-auto max-w-[calc(100%-1rem)] whitespace-normal rounded-md border border-destructive/20 bg-card p-2 text-left text-xs text-destructive shadow-sm"
          onClick={() => setWiringError("")}
        >
          {wiringError} ×
        </Button>
      )}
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
          size="icon-xs"
          variant={tool === "select" ? "secondary" : "ghost"}
          aria-label={t("common.selectTool")}
          title={t("common.selectV")}
          aria-pressed={tool === "select"}
          onClick={() => setTool("select")}
        >
          <MousePointer2 />
        </Button>
        <Button
          size="icon-xs"
          variant={tool === "hand" ? "secondary" : "ghost"}
          aria-label={t("common.handTool")}
          title={t("canvas.panHOrHoldSpace")}
          aria-pressed={tool === "hand"}
          onClick={() => setTool("hand")}
        >
          <Hand />
        </Button>
      </div>
      <CanvasZoom zoom={view.zoom} onZoom={zoom} onFit={fitAll} />
      <p id="canvas-navigation-help" className="sr-only">
        {t("canvas.dragPortsToLinkCardsOrCreateA")}
      </p>
    </div>
  );
  const editor = editorId ? displayed.find((item) => item.id === editorId) : undefined;
  return (
    <div ref={wheelSurface} className="relative flex min-h-0 min-w-0 flex-1" data-canvas-viewport>
      {surface}
      {visible && noteViewer && viewedNote?.kind === "note" && (
        <CanvasNoteViewer
          title={viewedNote.title || t("common.note")}
          text={viewedNote.text}
          trigger={noteViewer.trigger}
          onText={
            readonly || viewedNote.locked
              ? undefined
              : (text) => editNote(store, viewedNote.id, text)
          }
          onClose={() => setNoteViewer(null)}
        />
      )}
      {editor && hasGenerationSheet(editor) && (
        <CanvasGenerationSheet
          key={editor.id}
          store={store}
          node={editor}
          view={view}
          pane={viewportSize}
          catalog={catalog}
          onReference={revealReference}
          onClose={() => {
            onEditGeneration?.();
            root.current?.focus({ preventScroll: true });
          }}
        />
      )}
      {box && selectionToolbar && (
        <CanvasSelectionToolbar
          box={box}
          view={view}
          pane={viewportSize}
          hidden={!!(preview || marquee || wires.line)}
        >
          {selectionToolbar}
        </CanvasSelectionToolbar>
      )}
    </div>
  );
}

interface CardActions {
  begin: ReturnType<typeof useCanvasWires>["begin"];
  measure: (id: string, size: { width: number; height: number }) => void;
  editGeneration?: (id?: string) => void;
  viewNote: (id: string, trigger: HTMLButtonElement) => void;
  edit: (id: string, editing: boolean) => void;
  pointer: (event: PointerEvent, id: string) => void;
  resize: (event: PointerEvent, id: string) => void;
  keyboard: (event: KeyboardEvent, id: string) => void;
}

function editNote(store: CanvasStore, id: string, text: string) {
  store.edit(
    store
      .getSnapshot()
      .document.items.map((current) =>
        current.id === id && current.kind === "note" ? { ...current, text } : current,
      ),
    `note:${id}`,
  );
}

const ViewportCard = memo(function ViewportCard({
  groupPort,
  sessionId,
  store,
  document,
  item,
  editor,
  shot,
  readonly,
  selected,
  editing,
  blocked,
  wiring,
  autoHeight,
  actions,
}: {
  sessionId: string;
  store: CanvasStore;
  document: CanvasDocument;
  item: CanvasItem;
  editor?: boolean;
  shot?: number;
  readonly: boolean;
  selected: boolean;
  groupPort: boolean;
  editing: boolean;
  blocked: boolean;
  wiring: boolean;
  autoHeight: boolean;
  actions: RefObject<CardActions>;
}) {
  const t = useMessages();
  return (
    <CanvasItemView
      editor={
        editor === undefined
          ? undefined
          : { open: editor, change: (id) => actions.current.editGeneration?.(id) }
      }
      sessionId={sessionId}
      store={store}
      item={item}
      ports={
        <>
          {item.kind === "frame" && item.collapsed && !readonly && (
            <Button
              size="xs"
              variant="ghost"
              type="button"
              data-canvas-control
              className="absolute right-0 top-0 bg-card text-primary"
              aria-label={t("common.expandWithValue", { 0: item.title })}
              onClick={() =>
                store.edit(
                  document.items.map((i) => (i.id === item.id ? { ...i, collapsed: false } : i)),
                )
              }
            >
              {t("common.expand")}
            </Button>
          )}
          {shot !== undefined && (
            <span className="pointer-events-none absolute left-1 top-7 rounded bg-black/75 px-1.5 py-0.5 font-mono text-xs text-white">
              {String(shot).padStart(2, "0")}
            </span>
          )}
          {!readonly && !item.locked && item.kind !== "frame" && !blocked && (
            <WirePorts
              item={item}
              begin={(...args) => actions.current.begin(...args)}
              active={!groupPort && (selected || wiring)}
            />
          )}
        </>
      }
      autoHeight={autoHeight}
      onMeasure={(size) => actions.current.measure(item.id, size)}
      selected={selected}
      editing={editing}
      readonly={readonly}
      onViewNote={(trigger) => actions.current.viewNote(item.id, trigger)}
      onEdit={(value) => actions.current.edit(item.id, value)}
      onText={(text) => editNote(store, item.id, text)}
      onPointerDown={(event) => actions.current.pointer(event, item.id)}
      onResize={(event) => actions.current.resize(event, item.id)}
      onKeyDown={(event) => actions.current.keyboard(event, item.id)}
    />
  );
});

function CanvasMinimap({
  items,
  view,
  onCenter,
}: {
  items: CanvasItem[];
  view: Viewport;
  onCenter: (point: Point) => void;
}) {
  const t = useMessages();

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
      aria-label={t("canvas.canvasMinimapClickToNavigate")}
      title={t("canvas.clickOrDragToNavigate")}
      onPointerDown={(event) => {
        if (event.button !== 0) return;
        event.currentTarget.setPointerCapture(event.pointerId);
      }}
      onPointerMove={(event) => {
        if (!event.currentTarget.hasPointerCapture(event.pointerId)) return;
        event.stopPropagation();
        const size = event.currentTarget.getBoundingClientRect();
        onCenter({
          x: box.x + Math.max(0, Math.min(1, (event.clientX - size.left) / size.width)) * box.width,
          y:
            box.y + Math.max(0, Math.min(1, (event.clientY - size.top) / size.height)) * box.height,
        });
      }}
      className="absolute bottom-20 right-4 h-24 w-36 touch-none overflow-hidden rounded-lg border border-border bg-card shadow-sm"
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
        aria-label={t("canvas.overviewAtPercent", { 0: Math.round(view.zoom * 100) })}
      >
        <title>{t("canvas.canvasOverview")}</title>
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
