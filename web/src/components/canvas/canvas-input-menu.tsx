import { FileText, Image as ImageIcon, Music2, Plus, Type, Video } from "lucide-react";
import { Button } from "@/components/ui/button";
import { useMessages, valueLabel } from "@/i18n";
import { type CanvasDocument, type CanvasItem, canvasOutputType } from "@/lib/canvas";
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

export function workflowInputs(document: CanvasDocument, target: string) {
  const connected = new Set<string>();
  const successors = new Map<string, string[]>();
  for (const edge of document.edges ?? []) {
    if (edge.target === target) connected.add(edge.source);
    const targets = successors.get(edge.source) ?? [];
    targets.push(edge.target);
    successors.set(edge.source, targets);
  }
  const downstream = new Set([target]);
  for (const id of downstream) for (const child of successors.get(id) ?? []) downstream.add(child);
  return { connected, downstream };
}

export function addWorkflowInput(document: CanvasDocument, target: string, item: CanvasItem) {
  return {
    ...document,
    edges: [
      ...(document.edges ?? []),
      { id: crypto.randomUUID(), source: item.id, target, type: canvasOutputType(item) },
    ],
  };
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
  const depth = node.settings?.operation === "depth";
  const { connected, downstream } = workflowInputs(document, node.id);
  const candidates = document.items.filter(
    (item) => item.kind !== "frame" && !downstream.has(item.id) && !connected.has(item.id),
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
            (depth && (connected.size > 0 || canvasOutputType(item) !== "video"))
          }
          icon={itemIcon(item)}
          onClick={() => store.change(addWorkflowInput(document, node.id, item))}
          description={valueLabel(canvasOutputType(item))}
        >
          {canvasInputLabel(item)}
        </CanvasMenuAction>
      ))}
    </CanvasMenu>
  );
}
