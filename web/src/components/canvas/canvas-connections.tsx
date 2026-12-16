import { useMemo } from "react";
import { useMessages, valueLabel } from "@/i18n";
import type { CanvasDocument, CanvasItem } from "@/lib/canvas";
import { canvasLayoutConnections, canvasReferenceLabel } from "@/lib/canvas-creative";

export function CanvasConnections({
  document,
  displayed,
  selected,
  selectedEdge,
  zoom,
  onSelect,
}: {
  document: CanvasDocument;
  displayed: CanvasItem[];
  selected: string[];
  selectedEdge: string | null;
  zoom: number;
  onSelect: (id: string | null) => void;
}) {
  const t = useMessages();
  const connections = useMemo(
    () => canvasLayoutConnections(document, displayed),
    [document, displayed],
  );

  return (
    <svg
      className="pointer-events-none absolute left-0 top-0 z-[5] overflow-visible"
      width="1"
      height="1"
      aria-label={t("canvas.workflowConnections")}
    >
      <title>{t("canvas.workflowConnections")}</title>
      {connections.map(({ id, path, hitPath, arrow, source, target }) => {
        const edge = document.edges?.find((edge) => edge.id === id);
        const label = `${canvasReferenceLabel(source)} → ${canvasReferenceLabel(target)} · ${valueLabel(edge?.role ?? "reference")}${edge?.strength !== undefined ? ` · ${Math.round(edge.strength * 100)}%` : ""}`;
        const active = selectedEdge === id;
        return (
          <g
            key={id}
            opacity={
              active ||
              !selected.length ||
              selected.includes(source.id) ||
              selected.includes(target.id)
                ? 1
                : 0.12
            }
          >
            <path d={path} fill="none" stroke="var(--primary)" strokeWidth={active ? 3 : 2} />
            {arrow && <polygon points={arrow} fill="var(--primary)" />}
            {/* biome-ignore lint/a11y/useSemanticElements: SVG hit paths cannot be HTML buttons and implement keyboard activation. */}
            <path
              d={hitPath}
              fill="none"
              stroke="transparent"
              strokeWidth={14 / zoom}
              pointerEvents="stroke"
              role="button"
              tabIndex={0}
              aria-label={t("canvas.connection", { 0: label })}
              aria-pressed={active}
              data-canvas-control
              className="cursor-pointer outline-none focus-visible:stroke-primary/20"
              onPointerDown={(event) => event.stopPropagation()}
              onClick={(event) => {
                event.stopPropagation();
                onSelect(active ? null : id);
              }}
              onKeyDown={(event) => {
                if (["Enter", " ", "Escape"].includes(event.key)) {
                  event.preventDefault();
                  event.stopPropagation();
                  onSelect(event.key === "Escape" ? null : id);
                }
              }}
            >
              <title>{label}</title>
            </path>
          </g>
        );
      })}
    </svg>
  );
}
