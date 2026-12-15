import {
  Hand,
  Maximize,
  Minus,
  MousePointer2,
  MoveHorizontal,
  MoveVertical,
  Plus,
} from "lucide-react";
import {
  type Dispatch,
  type RefObject,
  type SetStateAction,
  useEffect,
  useRef,
  useState,
} from "react";
import { Button } from "@/components/ui/button";
import { useMessages, valueLabel } from "@/i18n";
import {
  expansionSize,
  type ImagePoint,
  type ImageSelection,
  type ImageSize,
  moveImageRegion,
  paintImageMask,
  resizeImageRegion,
} from "@/lib/image-editor";
import type { Crop } from "@/lib/media-selection";
import { cn } from "@/lib/utils";

type Gesture = {
  kind: "pan" | "draw" | "move" | "resize" | "brush" | "padding";
  start: ImagePoint;
  selection: ImageSelection;
  corner?: string;
  side?: "left" | "top" | "right" | "bottom";
  pan: ImagePoint;
  scale: number;
  annotationId?: string;
};

export function ImageEditorStage({
  image,
  url,
  name,
  size,
  action,
  mode,
  selection,
  setSelection,
  remember,
  brushSize,
  erasing,
  ratio,
  busy,
  onLoad,
  onError,
  resultUrl,
  compare,
  locate,
}: {
  image: RefObject<HTMLImageElement | null>;
  url: string;
  name: string;
  size: ImageSize;
  action: string;
  mode: "rectangle" | "brush";
  selection: ImageSelection;
  setSelection: Dispatch<SetStateAction<ImageSelection>>;
  remember: () => void;
  brushSize: number;
  erasing: boolean;
  ratio: string;
  busy: boolean;
  onLoad: () => void;
  onError: () => void;
  resultUrl?: string;
  compare: boolean;
  locate?: { region: Crop; version: number };
}) {
  const t = useMessages();

  const container = useRef<HTMLDivElement>(null);
  const overlay = useRef<HTMLCanvasElement>(null);
  const gesture = useRef<Gesture | null>(null);
  const [bounds, setBounds] = useState({ width: 800, height: 600 });
  const [view, setView] = useState({ x: 0, y: 0, zoom: 1 });
  const [hand, setHand] = useState(false);
  const [space, setSpace] = useState(false);
  const [fixedScale, setFixedScale] = useState<number | null>(null);
  const [resultSize, setResultSize] = useState<{
    url: string;
    width: number;
    height: number;
  } | null>(null);
  const expanded =
    action === "expand" ? expansionSize(size, selection.padding) : { ...size, x: 0, y: 0 };
  const measured = resultSize?.url === resultUrl ? resultSize : null;
  const displaySize = resultUrl && !compare && measured ? measured : expanded;
  const fit = Math.min(
    (bounds.width - 96) / displaySize.width,
    (bounds.height - 96) / displaySize.height,
    1,
  );
  const scale = fixedScale ?? Math.max(0.001, fit) * view.zoom;
  const annotating = action === "annotate";
  const selecting = !resultUrl && ["inpaint", "erase", "crop", "annotate"].includes(action);
  const rectangle = selecting && (mode === "rectangle" || action === "crop" || annotating);
  useEffect(() => {
    if (!locate) return;
    setView((value) => ({
      ...value,
      x: ((50 - locate.region.x - locate.region.width / 2) * size.width * fit * value.zoom) / 100,
      y: ((50 - locate.region.y - locate.region.height / 2) * size.height * fit * value.zoom) / 100,
    }));
  }, [locate, fit, size]);
  useEffect(() => {
    if (!container.current) return;
    const observer = new ResizeObserver(([entry]) => {
      if (entry.contentRect.width > 0 && entry.contentRect.height > 0)
        setBounds({ width: entry.contentRect.width, height: entry.contentRect.height });
    });
    observer.observe(container.current);
    return () => observer.disconnect();
  }, []);
  useEffect(() => {
    const node = container.current;
    if (!node) return;
    const wheel = (event: WheelEvent) => {
      event.preventDefault();
      setView((value) =>
        event.ctrlKey || event.metaKey
          ? {
              ...value,
              zoom: Math.max(0.25, Math.min(16, value.zoom * Math.exp(-event.deltaY * 0.005))),
            }
          : { ...value, x: value.x - event.deltaX, y: value.y - event.deltaY },
      );
    };
    node.addEventListener("wheel", wheel, { passive: false });
    return () => node.removeEventListener("wheel", wheel);
  }, []);
  useEffect(() => {
    const canvas = overlay.current;
    if (!canvas) return;
    const factor = Math.min(1, 2048 / Math.max(size.width, size.height));
    const previewSize = {
      width: Math.round(size.width * factor),
      height: Math.round(size.height * factor),
    };
    canvas.width = previewSize.width;
    canvas.height = previewSize.height;
    if (!selection.strokes.length) return;
    const context = canvas.getContext("2d");
    if (context) paintImageMask(context, previewSize, selection.strokes, true);
  }, [selection.strokes, size]);
  function point(event: React.PointerEvent): ImagePoint {
    const rect = image.current?.getBoundingClientRect();
    return rect && rect.width > 0 && rect.height > 0
      ? {
          x: Math.max(0, Math.min(100, ((event.clientX - rect.left) * 100) / rect.width)),
          y: Math.max(0, Math.min(100, ((event.clientY - rect.top) * 100) / rect.height)),
        }
      : { x: 0, y: 0 };
  }
  function pointerDown(event: React.PointerEvent<HTMLDivElement>) {
    if (event.button > 1 || (event.target as HTMLElement).closest("[data-view-control]")) return;
    const target = event.target as HTMLElement;
    const pan = hand || space || event.button === 1;
    if (busy && !pan) return;
    const side = target.closest<HTMLElement>("[data-padding]")?.dataset.padding as Gesture["side"];
    const corner = target.closest<HTMLElement>("[data-corner]")?.dataset.corner;
    const insideImage = !!target.closest("[data-image-surface]");
    const existingId = target.closest<HTMLElement>("[data-annotation]")?.dataset.annotation;
    if (annotating && !pan && !existingId && selection.annotations.length >= 8) return;
    const annotationId = annotating && !pan ? (existingId ?? crypto.randomUUID()) : undefined;
    const existingNote = selection.annotations.find((note) => note.id === existingId);

    if (!pan && !side && (!selecting || !insideImage)) return;
    event.preventDefault();
    event.currentTarget.focus();
    event.currentTarget.setPointerCapture(event.pointerId);
    const start = pan || side ? { x: event.clientX, y: event.clientY } : point(event);
    const kind = pan
      ? "pan"
      : side
        ? "padding"
        : corner
          ? "resize"
          : mode === "brush" && action !== "crop"
            ? "brush"
            : target.closest("[data-region]")
              ? "move"
              : "draw";
    gesture.current = {
      kind,
      start,
      selection: structuredClone(
        existingNote ? { ...selection, region: existingNote.region } : selection,
      ),
      corner,
      side,
      pan: { x: view.x, y: view.y },
      scale,
      annotationId,
    };
    if (!pan) remember();
    if (annotating && existingId)
      setSelection((value) => ({ ...value, activeAnnotation: existingId }));
    if (kind === "padding") setFixedScale(scale);
    if (kind === "brush")
      setSelection((value) => ({
        ...value,
        strokes: [
          ...value.strokes,
          { id: crypto.randomUUID(), points: [start], size: brushSize, erase: erasing },
        ],
      }));
    if (kind === "draw") {
      if (annotating && annotationId)
        setSelection((value) => ({
          ...value,
          activeAnnotation: annotationId,
          annotations: [
            ...value.annotations,
            { id: annotationId, region: { ...start, width: 0, height: 0 }, label: "" },
          ],
        }));
      else setSelection((value) => ({ ...value, region: { ...start, width: 0, height: 0 } }));
    }
  }
  function pointerMove(event: React.PointerEvent<HTMLDivElement>) {
    const current = gesture.current;
    if (!current) return;
    if (current.kind === "pan") {
      setView((value) => ({
        ...value,
        x: current.pan.x + event.clientX - current.start.x,
        y: current.pan.y + event.clientY - current.start.y,
      }));
      return;
    }
    if (current.kind === "padding" && current.side) {
      const side = current.side;
      const horizontal = side === "left" || side === "right";
      const delta = horizontal ? event.clientX - current.start.x : event.clientY - current.start.y;
      const sign = side === "left" || side === "top" ? -1 : 1;
      const length = horizontal ? size.width : size.height;
      const padding = {
        ...current.selection.padding,
        [side]: Math.max(
          0,
          Math.min(
            200,
            current.selection.padding[side] + (sign * delta * 100) / (current.scale * length),
          ),
        ),
      };
      const previous = expansionSize(size, current.selection.padding);
      const next = expansionSize(size, padding);
      setView((value) => ({
        ...value,
        x:
          current.pan.x + ((next.width - previous.width) / 2 - next.x + previous.x) * current.scale,
        y:
          current.pan.y +
          ((next.height - previous.height) / 2 - next.y + previous.y) * current.scale,
      }));
      setSelection((value) => ({ ...value, padding }));
      return;
    }
    const next = point(event);
    if (current.kind === "brush") {
      setSelection((value) => ({
        ...value,
        strokes: value.strokes.map((stroke, index) =>
          index === value.strokes.length - 1
            ? { ...stroke, points: [...stroke.points, next] }
            : stroke,
        ),
      }));
      return;
    }
    let region = current.selection.region;
    if (current.kind === "move" && region)
      region = moveImageRegion(region, {
        x: next.x - current.start.x,
        y: next.y - current.start.y,
      });
    if (current.kind === "resize" && region)
      region = resizeImageRegion(
        region,
        current.corner ?? "se",
        next,
        action === "crop" ? ratio : "free",
        size,
      );
    if (current.kind === "draw")
      region = resizeImageRegion(
        { ...current.start, width: 0, height: 0 },
        `${next.y < current.start.y ? "n" : "s"}${next.x < current.start.x ? "w" : "e"}`,
        next,
        action === "crop" ? ratio : "free",
        size,
      );
    setSelection((value) =>
      annotating && current.annotationId
        ? {
            ...value,
            annotations: value.annotations.map((note) =>
              note.id === current.annotationId && region ? { ...note, region } : note,
            ),
          }
        : { ...value, region },
    );
  }
  function endGesture() {
    const current = gesture.current;
    if (annotating && current?.kind === "draw" && current.annotationId)
      setSelection((value) => ({
        ...value,
        annotations: value.annotations.map((note) =>
          note.id === current.annotationId && (note.region.width < 0.1 || note.region.height < 0.1)
            ? {
                ...note,
                region: {
                  x: Math.max(0, Math.min(90, current.start.x - 5)),
                  y: Math.max(0, Math.min(90, current.start.y - 5)),
                  width: 10,
                  height: 10,
                },
              }
            : note,
        ),
      }));
    if (current?.kind === "padding")
      setView((value) => ({ ...value, zoom: current.scale / Math.max(0.001, fit) }));
    setFixedScale(null);
    gesture.current = null;
  }
  const activeNote = selection.annotations.find((note) => note.id === selection.activeAnnotation);
  const region = annotating ? activeNote?.region : selection.region;
  function changeRegion(next: Crop) {
    setSelection((value) =>
      annotating && activeNote
        ? {
            ...value,
            annotations: value.annotations.map((note) =>
              note.id === activeNote.id ? { ...note, region: next } : note,
            ),
          }
        : { ...value, region: next },
    );
  }
  return (
    <div
      ref={container}
      role="application"
      aria-label={t("canvas.imageEditingCanvas")}
      // biome-ignore lint/a11y/noNoninteractiveTabindex: The image application supports keyboard selection and pan.
      tabIndex={0}
      className={cn(
        "relative min-h-64 min-w-0 flex-1 touch-none overflow-hidden bg-muted/35 outline-none focus-visible:ring-2 focus-visible:ring-inset focus-visible:ring-ring",
        hand || space
          ? "cursor-grab active:cursor-grabbing"
          : selecting
            ? "cursor-crosshair"
            : "cursor-default",
      )}
      onPointerDown={pointerDown}
      onPointerMove={pointerMove}
      onPointerUp={endGesture}
      onPointerCancel={endGesture}
      onBlur={() => setSpace(false)}
      onKeyDown={(event) => {
        if ((event.target as HTMLElement).closest("button,input,select,textarea")) return;
        if (event.code === "Space") {
          event.preventDefault();
          setSpace(true);
        }
        if (event.key === "0") setView({ x: 0, y: 0, zoom: 1 });
        if (!busy && rectangle && region && event.key.startsWith("Arrow")) {
          event.preventDefault();
          remember();
          const distance = event.shiftKey ? 2 : 0.25;
          changeRegion(
            moveImageRegion(region, {
              x: event.key === "ArrowRight" ? distance : event.key === "ArrowLeft" ? -distance : 0,
              y: event.key === "ArrowDown" ? distance : event.key === "ArrowUp" ? -distance : 0,
            }),
          );
        }
      }}
      onKeyUp={(event) => {
        if (event.code === "Space") setSpace(false);
      }}
    >
      <div
        className="absolute left-1/2 top-1/2"
        style={{
          width: displaySize.width * scale,
          height: displaySize.height * scale,
          transform: `translate(calc(-50% + ${view.x}px), calc(-50% + ${view.y}px))`,
        }}
      >
        <div
          className="absolute inset-0 border border-primary/50 shadow-lg"
          style={{
            backgroundImage: "conic-gradient(#d9dfdd 25%, #f6f8f7 0 50%, #d9dfdd 0 75%, #f6f8f7 0)",
            backgroundSize: "16px 16px",
          }}
        />
        <div
          data-image-surface
          className="absolute"
          style={{
            left: expanded.x * scale,
            top: expanded.y * scale,
            width: size.width * scale,
            height: size.height * scale,
          }}
        >
          <img
            ref={image}
            src={url || undefined}
            alt={name}
            draggable={false}
            onLoad={onLoad}
            onError={onError}
            className="block size-full select-none"
            style={
              resultUrl
                ? compare
                  ? {
                      clipPath: `inset(0 ${100 - Math.max(0, Math.min(100, ((expanded.width / 2 - expanded.x) / size.width) * 100))}% 0 0)`,
                    }
                  : { opacity: 0 }
                : undefined
            }
          />
          {selecting && !rectangle && (
            <canvas
              ref={overlay}
              aria-label={t("canvas.selectionMaskPreview")}
              className="pointer-events-none absolute inset-0 size-full opacity-50"
            />
          )}
          {annotating &&
            selection.annotations.map(
              (note, index) =>
                note.id !== selection.activeAnnotation && (
                  <fieldset
                    key={note.id}
                    data-region
                    data-annotation={note.id}
                    aria-label={t("canvas.annotationRegion", { 0: index + 1 })}
                    className="absolute m-0 min-w-0 cursor-move p-0 border-2 border-primary/60 bg-primary/5"
                    style={{
                      left: `${note.region.x}%`,
                      top: `${note.region.y}%`,
                      width: `${note.region.width}%`,
                      height: `${note.region.height}%`,
                    }}
                  >
                    <span className="pointer-events-none absolute -top-3 left-1 flex size-6 items-center justify-center rounded-full bg-primary text-xs font-semibold text-primary-foreground shadow">
                      {index + 1}
                    </span>
                  </fieldset>
                ),
            )}
          {rectangle && region && region.width > 0 && region.height > 0 && (
            <fieldset
              data-region
              data-annotation={annotating ? activeNote?.id : undefined}
              aria-label={
                annotating
                  ? t("canvas.annotationRegion", {
                      0: selection.annotations.findIndex((note) => note.id === activeNote?.id) + 1,
                    })
                  : t("canvas.selectedImageRegion")
              }
              className="absolute m-0 min-w-0 cursor-move p-0 border-2 border-primary bg-primary/10"
              style={{
                left: `${region.x}%`,
                top: `${region.y}%`,
                width: `${region.width}%`,
                height: `${region.height}%`,
              }}
            >
              {annotating && (
                <span className="pointer-events-none absolute -top-3 left-1 flex size-6 items-center justify-center rounded-full bg-primary text-xs font-semibold text-primary-foreground shadow">
                  {selection.annotations.findIndex((note) => note.id === activeNote?.id) + 1}
                </span>
              )}
              {action === "crop" && (
                <div className="pointer-events-none absolute inset-0 grid grid-cols-3 grid-rows-3">
                  {["nw", "n", "ne", "w", "center", "e", "sw", "s", "se"].map((cell) => (
                    <span key={cell} className="border border-white/25" />
                  ))}
                </div>
              )}
              {["nw", "ne", "sw", "se"].map((corner) => (
                <button
                  key={corner}
                  type="button"
                  data-corner={corner}
                  aria-label={t("canvas.resizeSelection", { 0: corner })}
                  className="absolute z-10 size-6 -translate-x-1/2 -translate-y-1/2 rounded-full border border-primary bg-background shadow-sm after:absolute after:inset-2 after:rounded-full after:bg-primary"
                  style={{
                    left: corner.includes("w") ? 0 : "100%",
                    top: corner.includes("n") ? 0 : "100%",
                    cursor: corner === "nw" || corner === "se" ? "nwse-resize" : "nesw-resize",
                  }}
                  onKeyDown={(event) => {
                    if (!event.key.startsWith("Arrow")) return;
                    event.preventDefault();
                    event.stopPropagation();
                    remember();
                    const step = event.shiftKey ? 2 : 0.25;
                    const edge = {
                      x: region.x + (corner.includes("e") ? region.width : 0),
                      y: region.y + (corner.includes("s") ? region.height : 0),
                    };
                    changeRegion(
                      resizeImageRegion(
                        region,
                        corner,
                        {
                          x:
                            edge.x +
                            (event.key === "ArrowRight"
                              ? step
                              : event.key === "ArrowLeft"
                                ? -step
                                : 0),
                          y:
                            edge.y +
                            (event.key === "ArrowDown"
                              ? step
                              : event.key === "ArrowUp"
                                ? -step
                                : 0),
                        },
                        action === "crop" ? ratio : "free",
                        size,
                      ),
                    );
                  }}
                />
              ))}
            </fieldset>
          )}
        </div>
        {resultUrl && (
          <img
            src={resultUrl}
            alt={t("common.editedResult")}
            onLoad={(event) =>
              setResultSize({
                url: resultUrl,
                width: event.currentTarget.naturalWidth,
                height: event.currentTarget.naturalHeight,
              })
            }
            className="pointer-events-none absolute inset-0 size-full object-contain"
            style={compare ? { clipPath: "inset(0 0 0 50%)" } : undefined}
          />
        )}
        {compare && resultUrl && (
          <div className="pointer-events-none absolute inset-y-0 left-1/2 border-l-2 border-white shadow" />
        )}
        {!resultUrl &&
          action === "expand" &&
          (["left", "top", "right", "bottom"] as const).map((side) => (
            <button
              key={side}
              type="button"
              data-padding={side}
              aria-label={t("canvas.dragExpansionEdge", { 0: valueLabel(side) })}
              className="absolute z-10 h-7 w-7 -translate-x-1/2 -translate-y-1/2 rounded border border-primary bg-background text-xs text-primary shadow"
              style={{
                left: side === "left" ? 0 : side === "right" ? "100%" : "50%",
                top: side === "top" ? 0 : side === "bottom" ? "100%" : "50%",
                cursor: side === "left" || side === "right" ? "ew-resize" : "ns-resize",
              }}
            >
              {side === "left" || side === "right" ? (
                <MoveHorizontal className="mx-auto size-4" />
              ) : (
                <MoveVertical className="mx-auto size-4" />
              )}
            </button>
          ))}
      </div>
      {resultUrl && measured && (
        <p
          data-view-control
          className="absolute left-3 top-3 rounded-md border border-border bg-background/90 px-2 py-1 text-xs text-muted-foreground"
        >
          {t("canvas.editedResult")} {measured.width} × {measured.height}
        </p>
      )}
      <div
        data-view-control
        className="absolute bottom-4 left-1/2 flex -translate-x-1/2 items-center gap-1 rounded-xl border border-border bg-background/95 p-1.5 shadow-sm"
      >
        <Button
          type="button"
          size="icon-sm"
          variant={hand ? "secondary" : "ghost"}
          aria-label={hand ? t("canvas.useSelectionTool") : t("common.panImage")}
          onClick={() => setHand(!hand)}
        >
          {hand ? <MousePointer2 className="size-4" /> : <Hand className="size-4" />}
        </Button>
        <span className="mx-1 h-4 border-r border-border" />
        <Button
          type="button"
          size="icon-sm"
          variant="ghost"
          aria-label={t("canvas.zoomImageOut")}
          onClick={() =>
            setView((value) => ({ ...value, zoom: Math.max(0.25, value.zoom / 1.25) }))
          }
        >
          <Minus className="size-4" />
        </Button>
        <button
          type="button"
          className="min-w-14 text-xs tabular-nums"
          aria-label={t("canvas.viewImageAt100Percent")}
          onClick={() => setView({ x: 0, y: 0, zoom: 1 / Math.max(0.001, fit) })}
        >
          {Math.round(scale * 100)}%
        </button>
        <Button
          type="button"
          size="icon-sm"
          variant="ghost"
          aria-label={t("common.zoomImageIn")}
          onClick={() => setView((value) => ({ ...value, zoom: Math.min(16, value.zoom * 1.25) }))}
        >
          <Plus className="size-4" />
        </Button>
        <Button
          type="button"
          size="icon-sm"
          variant="ghost"
          aria-label={t("common.fitImage")}
          onClick={() => setView({ x: 0, y: 0, zoom: 1 })}
        >
          <Maximize className="size-4" />
        </Button>
      </div>
    </div>
  );
}
