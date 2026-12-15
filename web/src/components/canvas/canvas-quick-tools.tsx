import {
  Columns3,
  Film,
  GalleryHorizontal,
  GalleryVertical,
  Grid2X2,
  Layers,
  Maximize,
  Minimize2,
  Scan,
  UnfoldVertical,
} from "lucide-react";
import { useState } from "react";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { errorMessage } from "@/lib/api";
import { bounds, CANVAS_LIMIT, type CanvasItem, canvasObjectCount } from "@/lib/canvas";
import { canvasBoardItems } from "@/lib/canvas-creative";
import { type Arrangement, arrangeFrame, type Frame } from "@/lib/canvas-frames";
import { createSheet, sheetSources } from "@/lib/canvas-sheets";
import type { CanvasStore } from "@/lib/canvas-store";
import { createLinked } from "@/lib/canvas-wiring";

import { CanvasMenu, CanvasMenuAction, CanvasMenuHeading } from "./canvas-menu";
import { CanvasSelect } from "./canvas-select";
import { taskActions } from "./canvas-task-actions";
import { stepTypes } from "./canvas-wires";

function Count({ title, value, set }: { title: string; value: number; set: (v: number) => void }) {
  return (
    <label className="flex min-w-0 items-center justify-between gap-1 text-caption">
      {title}
      <CanvasSelect
        aria-label={title}
        value={value}
        className="w-16"
        onValueChange={(value) => set(Number(value))}
        options={[1, 2, 3, 4, 5, 6].map((n) => ({ value: String(n), label: String(n) }))}
      />
    </label>
  );
}
export function CanvasQuickTools({
  store,
  selection,
  layout,
  media,
  select,
  report,
  blocked,
}: {
  store: CanvasStore;
  selection: CanvasItem[];
  layout: () => CanvasItem[];
  media: boolean;
  select: (id: string) => void;
  report: (message: string) => void;
  blocked: string[];
}) {
  const doc = store.getSnapshot().document;
  const frame = selection.length === 1 && selection[0].kind === "frame" ? selection[0] : null;
  const images = media ? sheetSources(doc, selection) : [];
  const [columns, setColumns] = useState(
    frame?.columns ??
      Math.max(1, Math.min(6, images.length === 1 ? 3 : Math.ceil(Math.sqrt(images.length || 6)))),
  );
  const [rows, setRows] = useState(3);
  const [ratio, setRatio] = useState(16 / 9);
  const [numbered, setNumbered] = useState(true);
  const [busy, setBusy] = useState(false);
  const [open, setOpen] = useState(false);
  const ids = selection.map((item) => item.id);
  if (selection.some((i) => i.locked || blocked.includes(i.id))) return null;
  function perform(action: () => void) {
    try {
      action();
    } catch (e) {
      report(errorMessage(e));
    }
  }
  function arrange(mode: Arrangement) {
    const measured = layout().length ? layout() : canvasBoardItems(doc);
    if (!frame && canvasObjectCount(doc.items) >= CANVAS_LIMIT)
      throw new Error("Canvas item limit reached.");
    const rect = bounds(selection);
    if (!rect) return;
    const box: Frame = frame ?? {
      kind: "frame",
      id: crypto.randomUUID(),
      title: mode === "storyboard" ? "Storyboard" : "Untitled frame",
      x: Math.max(-100000, rect.x - 24),
      y: Math.max(-100000, rect.y - 48),
      width: 600,
      height: 400,
    };
    const placed = frame
      ? measured
      : measured
          .filter((item) => ids.includes(item.id))
          .map((item) => ({ ...item, group: box.id }));
    store.edit(arrangeFrame(frame ? doc.items : [...doc.items, box], placed, box, mode, columns));
    if (store.getSnapshot().error)
      throw new Error(store.getSnapshot().error ?? "Could not arrange cards.");
    select(box.id);
  }
  async function sheet(resolution: number) {
    setBusy(true);
    try {
      const id = await createSheet(
        store,
        images,
        columns,
        resolution ? Math.ceil(images.length / columns) : rows,
        resolution,
        ratio,
        numbered,
      );
      setOpen(false);
      select(id);
    } catch (e) {
      report(`${errorMessage(e)} Any uploaded tiles remain in Session files.`);
    } finally {
      setBusy(false);
    }
  }
  const trigger = frame ? "Frame tools" : "Quick actions";
  return (
    <>
      {frame && (
        <Button
          size="icon-xs"
          variant="ghost"
          aria-label={frame.collapsed ? "Expand frame" : "Collapse frame"}
          title={frame.collapsed ? "Expand frame" : "Collapse frame"}
          onClick={() => {
            store.edit(
              doc.items.map((item) =>
                item.id === frame.id ? { ...frame, collapsed: !frame.collapsed } : item,
              ),
            );
          }}
        >
          {frame.collapsed ? <UnfoldVertical /> : <Minimize2 />}
        </Button>
      )}
      <CanvasMenu
        label={trigger}
        open={open}
        onOpenChange={setOpen}
        trigger={
          <Button size="xs" variant="ghost" aria-label={trigger} title={trigger}>
            <Grid2X2 />
            <span className="hidden @min-[600px]/canvas:inline">{frame ? "Layout" : "Tools"}</span>
          </Button>
        }
      >
        {!frame && selection.every((i) => i.kind !== "frame") && (
          <>
            <CanvasMenuHeading>Use selected inputs</CanvasMenuHeading>
            {taskActions(store, selection, blocked, select).map((action) => (
              <CanvasMenuAction
                key={action.label}
                icon={action.icon}
                onClick={() => perform(action.action)}
              >
                {action.label}
              </CanvasMenuAction>
            ))}
            <CanvasMenuHeading>Create connected step</CanvasMenuHeading>
            <div className="grid grid-cols-2">
              {stepTypes.map(([kind, icon]) => (
                <CanvasMenuAction
                  key={kind}
                  icon={icon}
                  onClick={() =>
                    perform(() => {
                      const x = Math.max(...selection.map((i) => i.x + i.width)) + 64;
                      const next = createLinked(doc, ids, kind, { x, y: selection[0].y }, blocked);
                      store.change(next.document);
                      select(next.id);
                    })
                  }
                >
                  {kind[0].toUpperCase() + kind.slice(1)}
                </CanvasMenuAction>
              ))}
            </div>
          </>
        )}
        {(frame || selection.length > 1 || images.length === 1) && (
          <div className="grid grid-cols-2 gap-3 border-t px-2 py-2">
            <Count title="Columns" value={columns} set={setColumns} />
            {images.length === 1 && <Count title="Rows" value={rows} set={setRows} />}
          </div>
        )}
        {(frame || selection.length > 1) && (
          <>
            <CanvasMenuHeading>{frame ? "Frame layout" : "Group and arrange"}</CanvasMenuHeading>
            <div className="grid grid-cols-2">
              {(
                [
                  ["column", "Vertical", GalleryVertical],
                  ["row", "Horizontal", GalleryHorizontal],
                  ["grid", "Grid", Columns3],
                  ["storyboard", "Storyboard", Film],
                  ["fit", "Fit content", Maximize],
                  ["free", "Free layout", Layers],
                ] as const
              ).map(([mode, label, icon]) =>
                !frame && (mode === "free" || mode === "fit") ? null : (
                  <CanvasMenuAction
                    key={mode}
                    icon={icon}
                    onClick={() => perform(() => arrange(mode))}
                  >
                    {label}
                  </CanvasMenuAction>
                ),
              )}
            </div>
          </>
        )}
        {images.length > 0 && (
          <div className="border-t p-2">
            {images.length > columns * 6 && (
              <p className="text-xs text-muted-foreground">
                Increase columns or select fewer images. Maximum six rows.
              </p>
            )}
            {images.length === 1 ? (
              <Button
                size="xs"
                className="w-full"
                disabled={busy || rows * columns < 2}
                onClick={() => void sheet(0)}
              >
                <Scan />
                {busy ? "Splitting…" : `Split image into ${rows * columns} tiles`}
              </Button>
            ) : (
              <>
                <CanvasMenuHeading>Combine {images.length} images</CanvasMenuHeading>
                <div className="mb-2 flex justify-between text-xs">
                  <CanvasSelect
                    aria-label="Shot aspect ratio"
                    value={ratio}
                    className="w-24"
                    onValueChange={(value) => setRatio(Number(value))}
                    options={[
                      [16, 9],
                      [1, 1],
                      [9, 16],
                      [4, 3],
                      [3, 4],
                    ].map(([w, h]) => ({ value: String(w / h), label: `${w}:${h}` }))}
                  />
                  <label className="flex items-center gap-1">
                    <Input
                      density="compact"
                      type="checkbox"
                      checked={numbered}
                      onChange={(e) => setNumbered(e.target.checked)}
                    />
                    Number shots
                  </label>
                </div>
                <div className="flex gap-2">
                  {[2048, 4096].map((n) => (
                    <Button
                      size="xs"
                      className="flex-1"
                      key={n}
                      disabled={busy || images.length > columns * 6}
                      onClick={() => void sheet(n)}
                    >
                      {busy ? "Combining…" : `Merge ${n / 1024}K PNG`}
                    </Button>
                  ))}
                </div>
              </>
            )}
          </div>
        )}
      </CanvasMenu>
    </>
  );
}
