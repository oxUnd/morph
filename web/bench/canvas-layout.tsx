import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { createRoot } from "react-dom/client";
import { CanvasButton, CanvasWorkspace } from "../src/components/canvas/canvas-workspace";
import { api } from "../src/lib/api";
import { setAuth } from "../src/lib/auth";
import { type CanvasDocument, emptyCanvas } from "../src/lib/canvas";
import { SessionStreamContext } from "../src/lib/session-stream-context";
import { SessionStreams } from "../src/lib/session-streams";
import "../src/styles.css";

/* This opt-in fixture uses synthetic images and never calls a backend. */
setAuth("canvas-layout-fixture", "fixture");
const file = (id: string, path: string) => ({
  id,
  kind: "file" as const,
  x: 0,
  y: 0,
  width: 280,
  height: 240,
  file: {
    root: "output" as const,
    path,
    name: path,
    type: "file" as const,
    mime: "image/svg+xml",
    size_bytes: 200,
    modified_at: 1,
    stream_url: `/bench/${path}?fixture=1`,
  },
});
const wide = file("wide-result", "canvas-wide.svg");
const portrait = file("portrait-result", "canvas-portrait.svg");
const result = file("target-result", "canvas-wide.svg");
let board: CanvasDocument = {
  ...emptyCanvas(),
  items: [
    {
      id: "wide",
      kind: "generation",
      modality: "image",
      prompt: "A landscape result with compact controls.",
      x: 0,
      y: 0,
      width: 360,
      height: 440,
      status: "completed",
      versions: [
        { id: "landscape", file_id: wide.id, prompt: "Landscape", created_at: 1 },
        { id: "portrait", file_id: portrait.id, prompt: "Portrait", created_at: 2 },
      ],
      active_version: "landscape",
    },
    {
      id: "target",
      kind: "generation",
      modality: "image",
      prompt: "A connected result.",
      x: 440,
      y: 0,
      width: 360,
      height: 440,
      status: "completed",
      versions: [{ id: "result", file_id: result.id, prompt: "Result", created_at: 1 }],
      active_version: "result",
    },
    wide,
    portrait,
    result,
  ],
  edges: [{ id: "connection", source: "wide", target: "target", type: "image" }],
};
const upgrade = new URLSearchParams(location.search).has("upgrade");
let revision = "fixture";
const uploads = new Map<string, File>();
const history: { id: string; revision: string; updated_at: number; document: CanvasDocument }[] = [];
api.listCanvas = async () => ({
  ...(upgrade ? { workflow_api: true } : {}),
  role: "owner",
  nodes: [{ id: "board", revision, updated_at: 1, meta: board }],
});
api.fileMeta = async (_session, reference) => {
  const match = [wide, portrait, result].find((item) => item.file.path === reference.path);
  if (!match) {
    const uploaded = uploads.get(reference.path);
    if (uploaded) return { root: "workspace", path: reference.path, name: uploaded.name, type: "file", mime: uploaded.type, size_bytes: uploaded.size, modified_at: 1 };
    throw new Error(`Unknown fixture file: ${reference.path}`);
  }
  return { ...match.file };
};
api.saveCanvas = async (_session, _id, document) => {
  if (upgrade) { history.unshift({ id: revision, revision, updated_at: Date.now(), document: structuredClone(board) }); board = structuredClone(document); revision = crypto.randomUUID(); }
  return { id: "board", revision };
};
api.canvasRuns = async () => ({ items: [] });
api.canvasModels = async () => ({ media: [{ modality: "image", model: "gpt-image-2", provider: "openai", adapter: "openai-images", seed: false, estimated_cost: 0.2, estimated_credits: 200, estimate_unit: "megapixel" }] });
api.runCanvas = async () => { throw new Error("Model execution is disabled in this isolated fixture."); };
const resources = new Map<string, { id: string; session_id: string; author: string; revision: string; updated_at: number; name?: string; value: unknown; kind: string }>();
api.canvasResources = async (_session, kind) => ({ items: kind === "history" ? history.map((entry) => ({ ...entry, session_id: "fixture", author: "fixture", value: { document: entry.document } })) : [...resources.values()].filter((entry) => entry.kind === kind) }) as never;
api.canvasResource = async (_session, kind, id) => (kind === "history" ? { ...history.find((entry) => entry.id === id), value: { document: history.find((entry) => entry.id === id)?.document } } : resources.get(id)) as never;
api.putCanvasResource = async (_session, kind, id, _revision, value) => { const resource = { id, kind, session_id: "fixture", author: "fixture", revision: crypto.randomUUID(), updated_at: Date.now(), name: (value as { name?: string }).name, value }; resources.set(id, resource); return resource as never; };
api.removeCanvasResource = async (_session, _kind, id) => { resources.delete(id); };
api.canvasFile = async (_session, id) => { const item = session.canvas.getSnapshot().document.items.find((item) => item.id === id); if (item?.kind !== "file") throw new Error("Unknown fixture media"); return uploads.get(item.file.path) ?? (await fetch(`/bench/${item.file.path}`)).blob(); };
api.fileContent = async (_session, reference) => uploads.get(reference.path) ?? (await fetch(`/bench/${reference.path}`)).blob();
api.uploadFile = async (_session, file) => { const path = `uploads/${crypto.randomUUID()}-${file.name}`; uploads.set(path, file); return { root: "workspace", path, name: file.name, type: "file", mime: file.type, size_bytes: file.size, modified_at: Date.now() / 1000 }; };
api.createCanvas = async () => ({ id: "board", revision: "fixture" });
const streams = new SessionStreams(() => {});
const session = streams.get("fixture");
Object.assign(window, {
  canvasFixtureSnapshot: () => ({
    dirty: session.canvas.getSnapshot().dirty,
    items: session.canvas.getSnapshot().document.items,
  }),
});
createRoot(document.getElementById("root") as HTMLElement).render(
  <QueryClientProvider client={new QueryClient({ defaultOptions: { queries: { retry: false } } })}>
    <SessionStreamContext value={streams}>
      <div className="h-dvh bg-background text-foreground">
        <CanvasWorkspace sessionId="fixture">
          <div className="p-4"><CanvasButton /><p className="mt-4 text-sm">Isolated canvas layout fixture</p></div>
        </CanvasWorkspace>
      </div>
    </SessionStreamContext>
  </QueryClientProvider>,
);
