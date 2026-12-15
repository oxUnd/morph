import { Maximize, Minus, Plus } from "lucide-react";
import { useRef, useState } from "react";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { useMessages } from "@/i18n";
import { CANVAS_ZOOM_MAX, CANVAS_ZOOM_MIN } from "@/lib/canvas";

const zoomLevels = [CANVAS_ZOOM_MIN, 0.25, 0.5, 1, 2, CANVAS_ZOOM_MAX] as const;

export function adjacentZoom(zoom: number, direction: "in" | "out") {
  return direction === "in"
    ? zoomLevels.find((value) => value > zoom + 0.000001)
    : zoomLevels.filter((value) => value < zoom - 0.000001).at(-1);
}

export function CanvasZoom({
  zoom,
  onZoom,
  onFit,
}: {
  zoom: number;
  onZoom: (zoom: number) => void;
  onFit: () => void;
}) {
  const t = useMessages();

  const [draft, setDraft] = useState<string | null>(null);
  const cancelled = useRef(false);
  const changed = useRef(false);
  const percentage = String(Number((zoom * 100).toFixed(2)));
  const smaller = adjacentZoom(zoom, "out");
  const larger = adjacentZoom(zoom, "in");
  return (
    <div
      data-canvas-control
      className="absolute bottom-3 right-3 flex items-center gap-0.5 rounded border border-border bg-card p-1 shadow-sm"
    >
      <Button
        size="icon-xs"
        variant="ghost"
        aria-label={t("common.zoomOut")}
        disabled={smaller === undefined}
        onClick={() => smaller !== undefined && onZoom(smaller)}
      >
        <Minus />
      </Button>
      <span className="flex h-6 items-center rounded text-caption tabular-nums">
        <Input
          type="text"
          density="inline"
          inputMode="decimal"
          aria-label={t("canvas.canvasZoomPercentage")}
          title={t("canvas.zoom15300EnterToApplyEscapeTo")}
          value={draft ?? percentage}
          className="w-12 pl-1 text-right"
          onFocus={(event) => {
            cancelled.current = false;
            changed.current = false;
            setDraft(percentage);
            event.currentTarget.select();
          }}
          onChange={(event) => {
            changed.current = true;
            setDraft(event.currentTarget.value);
          }}
          onBlur={(event) => {
            setDraft(null);
            if (cancelled.current || !changed.current) {
              cancelled.current = false;
              return;
            }
            const text = event.currentTarget.value.trim();
            if (!/^[+-]?(?:\d+(?:\.\d*)?|\.\d+)\s*%?$/.test(text)) return;
            const percent = Number(text.replace(/%$/, "").trim());
            if (Number.isFinite(percent))
              onZoom(Math.max(CANVAS_ZOOM_MIN, Math.min(CANVAS_ZOOM_MAX, percent / 100)));
          }}
          onKeyDown={(event) => {
            if (event.key !== "Enter" && event.key !== "Escape") return;
            event.preventDefault();
            cancelled.current = event.key === "Escape";
            event.currentTarget.blur();
          }}
        />
        <span aria-hidden="true" className="pr-2">
          %
        </span>
      </span>
      <span className="sr-only" aria-live="polite">
        {percentage}%
      </span>
      <Button
        size="icon-xs"
        variant="ghost"
        aria-label={t("common.zoomIn")}
        disabled={larger === undefined}
        onClick={() => larger !== undefined && onZoom(larger)}
      >
        <Plus />
      </Button>
      <Button
        size="icon-xs"
        variant="ghost"
        aria-label={t("canvas.fitAllCanvasItems")}
        title={t("common.fitAll0")}
        onClick={onFit}
      >
        <Maximize />
      </Button>
    </div>
  );
}
