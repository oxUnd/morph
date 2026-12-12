import { type CanvasDocument, canvasSelection } from "./canvas";
import { canvasBoardItems, generationVersions } from "./canvas-creative";

export function canvasBranchIds(document: CanvasDocument, selected: string[]): string[] {
  const owners = new Map<string, string>();
  for (const node of document.items) {
    if (node.kind !== "generation") continue;
    for (const version of generationVersions(document, node))
      if (version.file_id) owners.set(version.file_id, node.id);
  }
  const visible = new Set(canvasBoardItems(document).map((item) => item.id));
  const resolve = (id: string) => (visible.has(id) ? id : (owners.get(id) ?? id));
  const seeds = new Set([...canvasSelection(document.items, selected)].map(resolve));
  const included = new Set(seeds);
  for (const direction of ["upstream", "downstream"] as const) {
    const reached = new Set(seeds);
    for (let pass = 0; pass < document.items.length; pass++) {
      const before = reached.size;
      for (const edge of document.edges ?? []) {
        const from = resolve(direction === "upstream" ? edge.target : edge.source);
        const to = resolve(direction === "upstream" ? edge.source : edge.target);
        if (reached.has(from)) reached.add(to);
      }
      if (reached.size === before) break;
    }
    for (const id of reached) included.add(id);
  }
  for (let pass = 0; pass < document.items.length; pass++) {
    const before = included.size;
    for (const item of document.items)
      if (included.has(item.id) && item.group) included.add(item.group);
    if (included.size === before) break;
  }
  return canvasBoardItems(document)
    .filter((item) => included.has(item.id))
    .map((item) => item.id);
}
