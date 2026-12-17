import { CirclePlus, Image as ImageIcon, Layers, Music, Plus, Type, Video } from "lucide-react";
import { type PointerEvent, useEffect, useRef, useState } from "react";
import { Button } from "@/components/ui/button";
import { msg, useMessages, valueLabel } from "@/i18n";
import { errorMessage } from "@/lib/api";
import { type CanvasItem, type Point, type Rect, toCanvas, type Viewport } from "@/lib/canvas";
import { canvasReferenceLabel, currentVersion } from "@/lib/canvas-creative";
import type { CanvasStore } from "@/lib/canvas-store";
import { availableTasks } from "@/lib/canvas-tasks";
import { createLinked, type Wire, wireDocument, wireHit } from "@/lib/canvas-wiring";
import { CanvasContextMenu } from "./canvas-context-menu";
import { CanvasDepth, canExtractDepth } from "./canvas-depth";
import { type ModelCatalog, stepUsage } from "./canvas-reference-limits";
import { taskActions } from "./canvas-task-actions";

export const stepTypes = [
  ["image", ImageIcon],
  ["video", Video],
  ["text", Type],
  ["audio", Music],
] as const;
type Drag = Wire & { pointer: number; from: Point; to: Point; hit?: string; invalid?: boolean };
export function useCanvasWires(
  store: CanvasStore,
  view: Viewport,
  displayed: CanvasItem[],
  selected: string[],
  blocked: string[],
  select: (ids: string[]) => void,
  activate: (id: string) => void,
  report: (error: string) => void,
  focus: () => void,
  catalog?: ModelCatalog,
  onDepthCreated?: (id: string) => void,
) {
  const drag = useRef<Drag | null>(null);
  const [line, setLine] = useState<Drag | null>(null);
  const [menu, setMenu] = useState<{
    ids: string[];
    world: Point;
    point: Point;
    insert?: string;
    depth?: boolean;
    pair?: boolean;
  } | null>(null);
  function cancel() {
    drag.current = null;
    setLine(null);
    setMenu(null);
  }
  function begin(
    event: PointerEvent,
    card: CanvasItem,
    reverse: boolean,
    replace?: string,
    from?: Point,
  ) {
    if (event.button !== 0) return;
    event.stopPropagation();
    event.preventDefault();
    const area = event.currentTarget.closest<HTMLElement>('[role="application"]');
    if (!area) return;
    area.focus({ preventScroll: true });
    area.setPointerCapture(event.pointerId);
    const ids =
      reverse || replace || !selected.includes(card.id)
        ? [card.id]
        : displayed.filter((i) => selected.includes(i.id) && i.kind !== "frame").map((i) => i.id);
    const start = from ?? { x: card.x + (reverse ? 0 : card.width), y: card.y + card.height / 2 };
    drag.current = { ids, reverse, replace, from: start, to: start, pointer: event.pointerId };
    setLine(drag.current);
  }
  function update(event: PointerEvent, local: Point, release = false) {
    const current = drag.current;
    if (!current) return false;
    if (current.pointer !== event.pointerId) return true;
    const to = toCanvas(local, view);
    const hit = wireHit(displayed, to, view.zoom);
    const doc = store.getSnapshot().document;
    if (release) {
      drag.current = null;
      setLine(null);
    }
    if (hit) {
      if (!release && current.hit === hit.id) {
        setLine({ ...current, to });
        return true;
      }
      current.hit = hit.id;
      current.invalid = false;
      const origin = displayed.find((item) => item.id === current.ids[0]);
      if (
        !current.reverse &&
        !current.replace &&
        current.ids.length === 1 &&
        origin &&
        origin.id !== hit.id &&
        !hit.locked &&
        !blocked.includes(hit.id) &&
        (hit.kind === "file" ||
          (hit.kind === "generation" &&
            currentVersion(doc, hit) &&
            availableTasks([hit, origin]).length > 1))
      ) {
        if (release)
          setMenu({
            ids: [hit.id, origin.id],
            world: to,
            point: { x: event.clientX, y: event.clientY },
            pair: true,
          });
        else setLine({ ...current, to, hit: hit.id, invalid: false });
        return true;
      }
      try {
        const next = wireDocument(doc, current, hit.id, blocked);
        for (const id of current.reverse ? current.ids : [hit.id]) {
          const usage = stepUsage(
            catalog,
            next,
            next.items.find((node) => node.id === id),
          );
          if (usage?.error) throw new Error(usage.error);
        }
        if (release) {
          store.change(next);
          select(current.reverse ? current.ids : [hit.id]);
        } else setLine({ ...current, to, hit: hit.id, invalid: false });
      } catch (error) {
        current.invalid = true;
        if (release) report(errorMessage(error));
        else setLine({ ...current, to, hit: hit.id, invalid: true });
      }
    } else if (release) {
      if (!current.reverse && !current.replace)
        setMenu({ ids: current.ids, world: to, point: { x: event.clientX, y: event.clientY } });
    } else {
      current.hit = undefined;
      current.invalid = false;
      setLine({ ...current, to });
    }
    return true;
  }
  const source = menu && !menu.insert && menu.ids.length === 1 ? menu.ids[0] : undefined;
  const canOpenDepth =
    !!source &&
    !!onDepthCreated &&
    !blocked.includes(source) &&
    canExtractDepth(store.getSnapshot().document, source);
  useEffect(() => {
    if (menu?.depth && !canOpenDepth) setMenu(null);
  }, [menu?.depth, canOpenDepth]);
  const picked = menu?.ids.flatMap((id) => displayed.find((item) => item.id === id) ?? []) ?? [];
  const actions =
    menu && !menu.insert
      ? taskActions(store, picked, blocked, activate, menu.pair ? undefined : menu.world)
      : [];
  if (menu?.pair && picked[0]?.kind === "generation") {
    actions.push({
      label: msg("canvas.connectAsReference"),
      icon: CirclePlus,
      action: () => {
        const [target, source] = menu.ids;
        const next = wireDocument(
          store.getSnapshot().document,
          { ids: [source], reverse: false },
          target,
          blocked,
        );
        const usage = stepUsage(
          catalog,
          next,
          next.items.find((item) => item.id === target),
        );
        if (usage?.error) throw new Error(usage.error);
        store.change(next);
        select([target]);
      },
    });
  }
  const menuView =
    menu &&
    (menu.depth ? (
      canOpenDepth && (
        <CanvasDepth
          store={store}
          source={source}
          disabled={false}
          report={report}
          created={onDepthCreated}
          placement={{ point: menu.point, world: menu.world, close: () => setMenu(null) }}
        />
      )
    ) : (
      <CanvasContextMenu
        point={menu.point}
        groups={
          menu.pair
            ? [actions]
            : [
                ...(actions.length ? [actions] : []),
                stepTypes
                  .filter(([kind]) => {
                    if (!menu.insert) return true;
                    const edge = store
                      .getSnapshot()
                      .document.edges?.find((edge) => edge.id === menu.insert);
                    return !edge?.type || edge.type === kind;
                  })
                  .map(([kind, icon]) => ({
                    icon,
                    preserveFocus: true,
                    label: msg(menu.insert ? "canvas.insertStep" : "canvas.newStep", {
                      kind: valueLabel(kind),
                    }),
                    action: () => {
                      const next = createLinked(
                        store.getSnapshot().document,
                        menu.ids,
                        kind,
                        menu.world,
                        blocked,
                        menu.insert,
                      );
                      const usage = stepUsage(
                        catalog,
                        next.document,
                        next.document.items.find((node) => node.id === next.id),
                      );
                      // A multi-input draft opens the model picker with the full
                      // selection. Its editor blocks running until it fits.
                      if (usage?.error && menu.ids.length === 1) {
                        report(usage.error);
                        return;
                      }
                      store.change(next.document);
                      activate(next.id);
                    },
                  })),
                ...(canOpenDepth
                  ? [
                      [
                        {
                          icon: Layers,
                          label: msg("canvas.extractVideoDepth"),
                          preserveFocus: true,
                          action: () => setMenu({ ...menu, depth: true }),
                        },
                      ],
                    ]
                  : []),
              ]
        }
        onClose={() => setMenu(null)}
        onError={(e) => report(errorMessage(e))}
        restoreFocus={focus}
      />
    ));
  return { begin, cancel, update, line, menuView, setMenu, active: () => !!drag.current };
}

export function SelectionWirePort({
  selection,
  box,
  view,
  wires,
}: {
  selection: CanvasItem[];
  box: Rect;
  view: Viewport;
  wires: ReturnType<typeof useCanvasWires>;
}) {
  const t = useMessages();
  const gap = 14;
  const verticalGap = 8;
  const from = { x: box.x + box.width + gap / view.zoom, y: box.y + box.height / 2 };
  return (
    <div
      className="pointer-events-none absolute rounded-xl border border-dashed border-primary/60"
      style={{
        left: view.x + box.x * view.zoom - gap,
        top: view.y + box.y * view.zoom - verticalGap,
        width: box.width * view.zoom + gap * 2,
        height: box.height * view.zoom + verticalGap * 2,
      }}
    >
      <Button
        type="button"
        data-canvas-control
        size="icon-compact"
        className="pointer-events-auto absolute left-full top-1/2 -translate-x-1/2 -translate-y-1/2 cursor-crosshair touch-none rounded-full ring-2 ring-card shadow-md"
        aria-label={t("canvas.connectSelection", { count: selection.length })}
        title={t("canvas.dragToAStepOrEmptySpace")}
        onPointerDown={(event) => wires.begin(event, selection[0], false, undefined, from)}
        onClick={(event) => {
          if (event.detail !== 0) return;
          const rect = event.currentTarget.getBoundingClientRect();
          wires.setMenu({
            ids: selection.map((item) => item.id),
            world: from,
            point: { x: rect.right, y: rect.top + rect.height / 2 },
          });
        }}
      >
        <Plus />
      </Button>
    </div>
  );
}

export function WirePorts({
  item,
  begin,
  active,
}: {
  item: CanvasItem;
  begin: ReturnType<typeof useCanvasWires>["begin"];
  active: boolean;
}) {
  const t = useMessages();

  return (
    <>
      {(item.kind === "generation" ? [true, false] : [false]).map((reverse) => (
        <button
          key={String(reverse)}
          type="button"
          data-canvas-control
          aria-label={`${reverse ? msg("canvas.connectInputTo") : msg("common.connectFrom")} ${canvasReferenceLabel(item)}`}
          title={reverse ? t("canvas.dragToAnInputCard") : t("canvas.dragToAStepOrEmptySpace")}
          className={`absolute top-1/2 z-20 flex size-5 touch-none cursor-crosshair items-center justify-center rounded-full bg-card text-primary shadow-sm transition-opacity hover:opacity-100 focus-visible:opacity-100 group-hover/canvas-item:opacity-100 ${active ? "opacity-100" : "opacity-0"}`}
          style={{
            left: reverse ? 0 : "100%",
            transform: "translate(-50%,-50%) scale(var(--canvas-port-scale, 1))",
          }}
          onPointerDown={(event) => begin(event, item, reverse)}
        >
          <CirclePlus className="size-5" />
        </button>
      ))}
    </>
  );
}
