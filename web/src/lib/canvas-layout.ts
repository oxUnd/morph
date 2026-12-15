import { msg } from "@/i18n";
import type { LayoutResult } from "../../../src/canvas/layout.js";
import { getToken } from "./auth";
import type { CanvasDocument, CanvasItem } from "./canvas";
import type { CanvasStore } from "./canvas-store";

async function compute(document: CanvasDocument, selected: string[]): Promise<LayoutResult> {
  if (typeof Worker === "undefined")
    return (await import("./canvas-layout-engine")).computeCanvasLayout(document, selected);
  const worker = new Worker(new URL("./canvas-layout.worker.ts", import.meta.url), {
    type: "module",
  });
  try {
    return await new Promise((resolve, reject) => {
      const timeout = setTimeout(
        () => reject(new Error(msg("canvas.canvasLayoutTimedOutTryASmallerSelection"))),
        5000,
      );
      worker.onmessage = (event: MessageEvent<{ result: LayoutResult; error?: string }>) => {
        clearTimeout(timeout);
        if (event.data.error) reject(new Error(event.data.error));
        else resolve(event.data.result);
      };
      worker.onerror = () => {
        clearTimeout(timeout);
        reject(new Error(msg("canvas.canvasLayoutFailedTryAgain")));
      };
      worker.postMessage({ document, selected });
    });
  } finally {
    worker.terminate();
  }
}

export async function tidyCanvas(
  store: CanvasStore,
  selected: string[],
  measured: CanvasItem[] = [],
) {
  const before = store.getSnapshot().document;
  const actor = getToken();
  const geometry = new Map(measured.map((item) => [item.id, item]));
  const result = await compute(
    { ...before, items: before.items.map((item) => geometry.get(item.id) ?? item) },
    selected,
  );
  if (getToken() !== actor || store.getSnapshot().document !== before)
    throw new Error(msg("canvas.theCanvasChangedWhileArrangingTryAgain"));
  const positions = new Map(result.positions.map((position) => [position.id, position]));
  const next = before.items.map((item) => {
    const position = positions.get(item.id);
    return position ? { ...item, x: position.x, y: position.y } : item;
  });
  if (positions.size) store.edit(next);
  return next;
}
