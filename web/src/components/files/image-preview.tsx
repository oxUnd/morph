import { Expand, Maximize, Minus, Plus } from "lucide-react";
import { useEffect, useId, useRef, useState } from "react";
import { Button } from "@/components/ui/button";
import { CloseButton } from "@/components/ui/close-button";
import { Dialog } from "@/components/ui/dialog";
import { useMessages } from "@/i18n";
import type { MediaInfo } from "@/lib/files";

type Point = { x: number; y: number };
type View = Point & { scale: number | null };
type ImageProps = {
  name: string;
  url: string;
  onError: () => void;
  onInfo?: (info: MediaInfo) => void;
};

function ImageViewport({
  name,
  url,
  onError,
  onInfo,
  onExpand,
}: ImageProps & { onExpand?: () => void }) {
  const t = useMessages();

  const viewport = useRef<HTMLDivElement>(null);
  const pointers = useRef(new Map<number, Point>());
  const help = useId();
  const [size, setSize] = useState({ width: 0, height: 0 });
  const [bounds, setBounds] = useState({ width: 0, height: 0 });
  const [view, setView] = useState<View>({ x: 0, y: 0, scale: null });
  const fit =
    size.width && bounds.width
      ? Math.min(
          Math.max(1, bounds.width - 32) / size.width,
          Math.max(1, bounds.height - 32) / size.height,
          1,
        )
      : 1;
  const scale = view.scale ?? fit;
  function constrain(next: View): View {
    const factor = next.scale ?? fit;
    const maxX = Math.max(0, (size.width * factor - bounds.width + 32) / 2);
    const maxY = Math.max(0, (size.height * factor - bounds.height + 32) / 2);
    return {
      ...next,
      x: Math.max(-maxX, Math.min(maxX, next.x)),
      y: Math.max(-maxY, Math.min(maxY, next.y)),
    };
  }
  const position = constrain(view);
  const ready = size.width > 0;
  const canPan = size.width * scale > bounds.width - 32 || size.height * scale > bounds.height - 32;
  function zoom(factor: number, anchor: Point = { x: 0, y: 0 }) {
    setView((current) => {
      const previous = constrain(current);
      const previousScale = current.scale ?? fit;
      const nextScale = Math.max(Math.min(fit, 0.01), Math.min(8, factor));
      const ratio = nextScale / previousScale;
      return constrain({
        scale: nextScale,
        x: anchor.x - (anchor.x - previous.x) * ratio,
        y: anchor.y - (anchor.y - previous.y) * ratio,
      });
    });
  }
  function pan(delta: Point) {
    setView((current) => {
      const previous = constrain(current);
      return constrain({ ...previous, x: previous.x + delta.x, y: previous.y + delta.y });
    });
  }
  useEffect(() => {
    const node = viewport.current;
    if (!node) return;
    if (typeof ResizeObserver === "undefined") {
      const measure = () => {
        const rect = node.getBoundingClientRect();
        setBounds({ width: rect.width, height: rect.height });
      };
      measure();
      window.addEventListener("resize", measure);
      return () => window.removeEventListener("resize", measure);
    }
    const observer = new ResizeObserver(([entry]) => {
      setBounds({ width: entry.contentRect.width, height: entry.contentRect.height });
    });
    observer.observe(node);
    return () => observer.disconnect();
  }, []);
  useEffect(() => {
    const node = viewport.current;
    if (!node || !ready) return;
    function wheel(event: WheelEvent) {
      if (event.ctrlKey || event.metaKey) {
        event.preventDefault();
        const rect = node?.getBoundingClientRect();
        if (rect)
          zoom(scale * Math.exp(-event.deltaY * 0.005), {
            x: event.clientX - rect.left - rect.width / 2,
            y: event.clientY - rect.top - rect.height / 2,
          });
      } else if (canPan) {
        event.preventDefault();
        const unit = event.deltaMode === 1 ? 16 : event.deltaMode === 2 ? bounds.height : 1;
        pan({ x: -event.deltaX * unit, y: -event.deltaY * unit });
      }
    }
    node.addEventListener("wheel", wheel, { passive: false });
    return () => node.removeEventListener("wheel", wheel);
  });
  return (
    <div className="absolute inset-0 flex min-h-0 min-w-0 flex-col bg-muted/30">
      <div
        ref={viewport}
        role="application"
        aria-label={t("files.imageViewport", { 0: name })}
        aria-describedby={help}
        // biome-ignore lint/a11y/noNoninteractiveTabindex: image viewport owns keyboard zoom and pan
        tabIndex={0}
        className={`relative min-h-0 min-w-0 flex-1 touch-none overflow-hidden outline-none focus-visible:ring-2 focus-visible:ring-inset focus-visible:ring-ring ${canPan ? "cursor-grab active:cursor-grabbing" : ""}`}
        onKeyDown={(event) => {
          if (event.ctrlKey || event.metaKey || event.altKey) return;
          if (
            ["+", "=", "-", "0", "1", "ArrowLeft", "ArrowRight", "ArrowUp", "ArrowDown"].includes(
              event.key,
            )
          )
            event.preventDefault();
          if (event.key === "+" || event.key === "=") zoom(scale * 1.25);
          if (event.key === "-") zoom(scale / 1.25);
          if (event.key === "0") setView({ x: 0, y: 0, scale: null });
          if (event.key === "1") setView({ x: 0, y: 0, scale: 1 });
          const step = event.shiftKey ? 160 : 40;
          if (event.key.startsWith("Arrow"))
            pan({
              x: event.key === "ArrowLeft" ? step : event.key === "ArrowRight" ? -step : 0,
              y: event.key === "ArrowUp" ? step : event.key === "ArrowDown" ? -step : 0,
            });
        }}
        onPointerDown={(event) => {
          if (event.button !== 0) return;
          event.currentTarget.focus();
          event.currentTarget.setPointerCapture(event.pointerId);
          pointers.current.set(event.pointerId, { x: event.clientX, y: event.clientY });
        }}
        onPointerMove={(event) => {
          const previous = pointers.current.get(event.pointerId);
          if (!previous) return;
          const other = [...pointers.current.entries()].find(([id]) => id !== event.pointerId)?.[1];
          const next = { x: event.clientX, y: event.clientY };
          if (other) {
            const before = Math.hypot(previous.x - other.x, previous.y - other.y);
            const after = Math.hypot(next.x - other.x, next.y - other.y);
            const rect = event.currentTarget.getBoundingClientRect();
            if (before > 0)
              zoom((scale * after) / before, {
                x: (previous.x + other.x) / 2 - rect.left - rect.width / 2,
                y: (previous.y + other.y) / 2 - rect.top - rect.height / 2,
              });
          }
          pan({
            x: (next.x - previous.x) / (other ? 2 : 1),
            y: (next.y - previous.y) / (other ? 2 : 1),
          });
          pointers.current.set(event.pointerId, next);
        }}
        onPointerUp={(event) => pointers.current.delete(event.pointerId)}
        onPointerCancel={(event) => pointers.current.delete(event.pointerId)}
        onLostPointerCapture={(event) => pointers.current.delete(event.pointerId)}
      >
        {!ready && (
          <span
            role="status"
            aria-label={t("common.loadingImage")}
            className="absolute inset-0 grid place-items-center text-sm text-muted-foreground"
          >
            {t("files.loadingImage")}
          </span>
        )}
        <img
          src={url}
          alt={name}
          draggable={false}
          className="absolute left-1/2 top-1/2 block max-w-none select-none"
          style={{
            width: ready ? size.width * scale : undefined,
            height: ready ? size.height * scale : undefined,
            opacity: ready ? 1 : 0,
            transform: `translate(calc(-50% + ${position.x}px), calc(-50% + ${position.y}px))`,
          }}
          onLoad={(event) => {
            const { naturalWidth: width, naturalHeight: height } = event.currentTarget;
            if (width > 0 && height > 0) {
              setSize({ width, height });
              onInfo?.({ width, height });
            } else onError();
          }}
          onError={onError}
        />
      </div>
      <p id={help} className="sr-only">
        {t("files.dragOrUseArrowKeysToPanPlus")}
      </p>
      <fieldset
        aria-label={t("files.imageViewControls")}
        className="flex shrink-0 items-center justify-center gap-1 border-t border-border bg-background px-2 py-1.5"
      >
        <Button
          size="icon-sm"
          variant="ghost"
          aria-label={t("common.zoomOut")}
          title={t("common.zoomOutLabel")}
          disabled={!ready || scale <= Math.min(fit, 0.01)}
          onClick={() => zoom(scale / 1.25)}
        >
          <Minus />
        </Button>
        <Button
          size="sm"
          variant="ghost"
          className="w-14 px-1 tabular-nums"
          aria-label={t("files.actualSize100")}
          title={t("files.actualSize1")}
          disabled={!ready}
          onClick={() => setView({ x: 0, y: 0, scale: 1 })}
        >
          <span aria-live="polite">{ready ? `${Math.round(scale * 100)}%` : "—"}</span>
        </Button>
        <Button
          size="icon-sm"
          variant="ghost"
          aria-label={t("common.zoomIn")}
          title={t("common.zoomInLabel")}
          disabled={!ready || scale >= 8}
          onClick={() => zoom(scale * 1.25)}
        >
          <Plus />
        </Button>
        <span className="mx-1 h-4 border-l border-border" />
        <Button
          size="icon-sm"
          variant="ghost"
          aria-label={t("common.fitImage")}
          title={t("common.fitImage0")}
          disabled={!ready}
          onClick={() => setView({ x: 0, y: 0, scale: null })}
        >
          <Maximize />
        </Button>
        {onExpand && (
          <Button
            size="icon-sm"
            variant="ghost"
            aria-label={t("files.openFocusedImageView")}
            title={t("files.openFocusedView")}
            onClick={onExpand}
          >
            <Expand />
          </Button>
        )}
      </fieldset>
    </div>
  );
}

function FocusedImage({ onClose, ...image }: ImageProps & { onClose: () => void }) {
  const t = useMessages();

  const dialog = useRef<HTMLDialogElement>(null);
  const title = useId();
  useEffect(() => {
    const previous = document.activeElement;
    const node = dialog.current;
    node?.showModal();
    return () => {
      if (node?.open) node.close();
      if (previous instanceof HTMLElement && previous.isConnected) previous.focus();
    };
  }, []);
  return (
    <Dialog
      ref={dialog}
      aria-labelledby={title}
      onClose={onClose}
      onCancel={(event) => {
        event.preventDefault();
        onClose();
      }}
      onKeyDown={(event) => {
        if (event.key !== "Tab") return;
        const controls = event.currentTarget.querySelectorAll<HTMLElement>(
          'button:not([disabled]), [tabindex="0"]',
        );
        const first = controls[0];
        const last = controls[controls.length - 1];
        if (event.shiftKey && document.activeElement === first) {
          event.preventDefault();
          last?.focus();
        } else if (!event.shiftKey && document.activeElement === last) {
          event.preventDefault();
          first?.focus();
        }
      }}
      className="fixed inset-0 h-[calc(100dvh-24px)] max-h-none w-[calc(100vw-24px)] max-w-none overflow-hidden bg-background p-0"
    >
      <div className="flex h-full min-h-0 flex-col">
        <div className="flex shrink-0 items-center gap-3 border-b border-border px-3 py-2">
          <h2 id={title} title={image.name} className="min-w-0 flex-1 truncate text-sm font-medium">
            {image.name}
          </h2>
          <CloseButton
            aria-label={t("files.closeFocusedView")}
            title={t("files.closeEscape")}
            onClick={onClose}
          />
        </div>
        <div className="relative min-h-0 flex-1">
          <ImageViewport {...image} />
        </div>
      </div>
    </Dialog>
  );
}

export function ImagePreview(props: ImageProps) {
  const [focused, setFocused] = useState(false);
  return (
    <>
      <ImageViewport {...props} onExpand={() => setFocused(true)} />
      {focused && <FocusedImage {...props} onClose={() => setFocused(false)} />}
    </>
  );
}
