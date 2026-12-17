import { type ButtonHTMLAttributes, type DragEvent, type KeyboardEvent, useState } from "react";
import type { CanvasGeneration } from "@/lib/canvas-creative";
import type { CanvasStore } from "@/lib/canvas-store";
import { taskOf } from "@/lib/canvas-tasks";

const inputType = "application/x-morph-canvas-input";
export type CanvasInputHandle = Pick<
  ButtonHTMLAttributes<HTMLButtonElement>,
  "draggable" | "onDragStart" | "onDragEnd" | "onKeyDown"
>;

export function useCanvasInputOrder(store: CanvasStore, node: CanvasGeneration, readonly: boolean) {
  const [over, setOver] = useState<string>();
  const document = store.getSnapshot().document;
  const inputs = (document.edges ?? []).filter((edge) => edge.target === node.id);
  const enabled =
    !readonly && !taskOf(node) && node.settings?.operation !== "depth" && inputs.length > 1;

  function move(id: string, to: number) {
    const from = inputs.findIndex((edge) => edge.id === id);
    if (!enabled || from < 0 || to === from || to < 0 || to >= inputs.length) return;
    const sorted = inputs.slice();
    sorted.splice(to, 0, ...sorted.splice(from, 1));
    let index = 0;
    store.change({
      ...document,
      edges: document.edges?.map((edge) => (edge.target === node.id ? sorted[index++] : edge)),
    });
  }

  function handle(index: number): CanvasInputHandle | undefined {
    if (!enabled) return;
    const id = inputs[index].id;
    return {
      draggable: true,
      onDragStart(event: DragEvent) {
        event.stopPropagation();
        event.dataTransfer.effectAllowed = "move";
        event.dataTransfer.setData(inputType, id);
      },
      onDragEnd: () => setOver(undefined),
      onKeyDown(event: KeyboardEvent) {
        if (event.altKey || event.metaKey || event.ctrlKey || event.shiftKey) return;
        const previous = event.key === "ArrowLeft" || event.key === "ArrowUp";
        if (!previous && event.key !== "ArrowRight" && event.key !== "ArrowDown") return;
        event.preventDefault();
        event.stopPropagation();
        move(id, previous ? index - 1 : index + 1);
      },
    };
  }

  function target(index: number) {
    if (!enabled) return;
    const id = inputs[index].id;
    return {
      "data-drop-target": over === id || undefined,
      onDragOver(event: DragEvent) {
        if (!event.dataTransfer.types.includes(inputType)) return;
        event.preventDefault();
        event.stopPropagation();
        event.dataTransfer.dropEffect = "move";
        setOver(id);
      },
      onDrop(event: DragEvent) {
        if (!event.dataTransfer.types.includes(inputType)) return;
        event.stopPropagation();
        event.preventDefault();
        setOver(undefined);
        move(event.dataTransfer.getData(inputType), index);
      },
    };
  }
  return { enabled, inputs, move, handle, target };
}
