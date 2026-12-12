import { useId } from "react";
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
  const marker = useId().replaceAll(":", "");
  return (
    <svg
      className="pointer-events-none absolute left-0 top-0 z-[5] overflow-visible"
      width="1"
      height="1"
      aria-label="Workflow connections"
    >
      <title>Workflow connections</title>
      <defs>
        <marker
          id={marker}
          viewBox="0 0 8 8"
          refX="7"
          refY="4"
          markerWidth="8"
          markerHeight="8"
          markerUnits="userSpaceOnUse"
          orient="auto"
        >
          <polygon points="0,0 8,4 0,8" fill="var(--primary)" />
        </marker>
      </defs>
      {canvasLayoutConnections(document, displayed).map(({ id, path, source, target }) => {
        const edge = document.edges?.find((edge) => edge.id === id);
        const label = `${canvasReferenceLabel(source)} → ${canvasReferenceLabel(target)} · ${edge?.role?.replaceAll("_", " ") ?? "reference"}${edge?.strength !== undefined ? ` · ${Math.round(edge.strength * 100)}%` : ""}`;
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
            <path
              d={path}
              fill="none"
              stroke="var(--primary)"
              strokeWidth={active ? 3 : 2}
              markerEnd={`url(#${marker})`}
            />
            {/* biome-ignore lint/a11y/useSemanticElements: SVG hit paths cannot be HTML buttons and implement keyboard activation. */}
            <path
              d={path}
              fill="none"
              stroke="transparent"
              strokeWidth={14 / zoom}
              pointerEvents="stroke"
              role="button"
              tabIndex={0}
              aria-label={`Connection: ${label}`}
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
