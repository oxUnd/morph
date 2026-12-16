import { FileText, Image as ImageIcon, Music2, Plus, Type, Video } from "lucide-react";
import { Button } from "@/components/ui/button";
import { useMessages, valueLabel } from "@/i18n";
import { type CanvasItem, canvasOutputType } from "@/lib/canvas";
import { type CanvasGeneration, canvasInputLabel } from "@/lib/canvas-creative";
import type { CanvasStore } from "@/lib/canvas-store";
import { CanvasMenu, CanvasMenuAction } from "./canvas-menu";
import type { ReferenceUsage } from "./canvas-reference-limits";

export function itemIcon(item: CanvasItem) {
  const type = canvasOutputType(item);
  return type === "image"
    ? ImageIcon
    : type === "video"
      ? Video
      : type === "audio"
        ? Music2
        : type === "text"
          ? Type
          : FileText;
}

export function CanvasInputMenu({
  store,
  node,
  disabled,
  usage,
  compact = false,
}: {
  store: CanvasStore;
  node: CanvasGeneration;
  disabled: boolean;
  usage: ReferenceUsage;
  compact?: boolean;
}) {
  const t = useMessages();
  const { document } = store.getSnapshot();
  const items = document.items;
  const depth = node.settings?.operation === "depth";
  const inputs = (document.edges ?? []).filter((edge) => edge.target === node.id);
  const downstream = new Set([node.id]);
  for (let pass = 0; pass < items.length; pass++) {
    const count = downstream.size;
    for (const edge of document.edges ?? [])
      if (downstream.has(edge.source)) downstream.add(edge.target);
    if (downstream.size === count) break;
  }
  const candidates = items.filter(
    (item) =>
      item.kind !== "frame" &&
      !downstream.has(item.id) &&
      !inputs.some((edge) => edge.source === item.id),
  );
  return (
    <CanvasMenu
      label={t("canvas.chooseWorkflowInput")}
      align="end"
      trigger={
        <Button
          size={compact ? "icon-sm" : "xs"}
          className={compact ? "rounded-full" : undefined}
          title={t("canvas.addWorkflowInput")}
          variant="ghost"
          disabled={disabled || !candidates.length}
          aria-label={t("canvas.addWorkflowInput")}
        >
          <Plus />
          {!compact && t("common.add")}
        </Button>
      }
    >
      {candidates.map((item) => (
        <CanvasMenuAction
          key={item.id}
          disabled={
            disabled ||
            usage?.blocked(item) ||
            (depth && (inputs.length > 0 || canvasOutputType(item) !== "video"))
          }
          icon={itemIcon(item)}
          onClick={() =>
            store.change({
              ...document,
              edges: [
                ...(document.edges ?? []),
                {
                  id: crypto.randomUUID(),
                  source: item.id,
                  target: node.id,
                  type: canvasOutputType(item),
                },
              ],
            })
          }
          description={valueLabel(canvasOutputType(item))}
        >
          {canvasInputLabel(item)}
        </CanvasMenuAction>
      ))}
    </CanvasMenu>
  );
}
