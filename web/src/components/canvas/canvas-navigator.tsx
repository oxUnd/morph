import { Focus, Search } from "lucide-react";
import { useMemo, useRef, useState } from "react";
import type { CanvasDocument } from "@/lib/canvas";
import { canvasBoardItems, canvasReferenceLabel, currentVersion } from "@/lib/canvas-creative";
import { CanvasButton as Button } from "./canvas-button";
import { CanvasMenu } from "./canvas-menu";

export function CanvasNavigator({
  document,
  selected,
  focused,
  onFocus,
  onReveal,
}: {
  document: CanvasDocument;
  selected: string[];
  focused: boolean;
  onFocus: () => void;
  onReveal: (id: string) => void;
}) {
  const [open, setOpen] = useState(false);
  const navigating = useRef(false);
  const [query, setQuery] = useState("");
  const index = useMemo(
    () =>
      open
        ? canvasBoardItems(document).map((item) => ({
            item,
            content:
              `${canvasReferenceLabel(item)} ${item.id} ${item.kind} ${item.kind === "generation" ? `${item.modality} ${item.prompt} ${currentVersion(document, item)?.text ?? ""}` : item.kind === "note" ? item.text : ""}`.toLocaleLowerCase(),
          }))
        : [],
    [document, open],
  );
  const term = query.trim().toLocaleLowerCase();
  const items = index
    .filter((entry) => !term || entry.content.includes(term))
    .map((entry) => entry.item);
  return (
    <>
      <CanvasMenu
        label="Find canvas card"
        open={open}
        onOpenChange={(value) => {
          if (value) navigating.current = false;
          setOpen(value);
        }}
        onCloseAutoFocus={(event) => {
          if (navigating.current) event.preventDefault();
        }}
        trigger={
          <Button size="icon-sm" variant="ghost" aria-label="Find canvas card" title="Find card">
            <Search />
          </Button>
        }
      >
        <label className="block px-2 pt-2 text-[11px] text-muted-foreground">
          Find a card by name, content or ID
          <input
            autoComplete="off"
            aria-label="Search canvas cards"
            value={query}
            onChange={(event) => setQuery(event.target.value)}
            className="mt-1 h-8 w-full rounded border border-input bg-background px-2 text-foreground outline-none focus-visible:ring-1 focus-visible:ring-ring"
          />
        </label>
        <ul aria-label="Matching canvas cards" className="mt-1 max-h-72 overflow-y-auto">
          {items.map((item) => (
            <li key={item.id}>
              <button
                type="button"
                className="w-full rounded px-2 py-1.5 text-left text-[11px] outline-none hover:bg-accent focus-visible:bg-accent"
                aria-label={`Go to ${canvasReferenceLabel(item)} (${item.id})`}
                onClick={() => {
                  navigating.current = true;
                  onReveal(item.id);
                  setOpen(false);
                }}
              >
                <span className="block truncate">{canvasReferenceLabel(item)}</span>
                <span className="block truncate text-[10px] text-muted-foreground">
                  {item.kind === "generation" ? item.modality : item.kind} · {item.id}
                </span>
              </button>
            </li>
          ))}
        </ul>
        {!items.length && (
          <p role="status" className="p-2 text-[11px] text-muted-foreground">
            No matching cards.
          </p>
        )}
      </CanvasMenu>
      <Button
        size="icon-sm"
        variant={focused ? "secondary" : "ghost"}
        aria-label={focused ? "Show entire canvas" : "Focus selected branch"}
        title={focused ? "Show entire canvas" : "Focus selected branch"}
        aria-pressed={focused}
        disabled={!focused && !selected.length}
        onClick={onFocus}
      >
        <Focus />
      </Button>
    </>
  );
}
