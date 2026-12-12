import { layoutCanvasGraph } from "../../../src/canvas/layout.js";
import dagre from "../../../vendor/dagre/dagre.esm.js";
import type { CanvasDocument } from "./canvas";

export function computeCanvasLayout(document: CanvasDocument, selected: string[]) {
  return layoutCanvasGraph(document, { node_ids: selected.length ? selected : undefined }, dagre);
}
