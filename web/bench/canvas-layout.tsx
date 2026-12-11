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
const board: CanvasDocument = {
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
api.listCanvas = async () => ({
  role: "owner",
  nodes: [{ id: "board", revision: "fixture", updated_at: 1, meta: board }],
});
api.fileMeta = async (_session, reference) => {
  const match = [wide, portrait, result].find((item) => item.file.path === reference.path);
  if (!match) throw new Error(`Unknown fixture file: ${reference.path}`);
  return { ...match.file };
};
api.saveCanvas = async () => ({ id: "board", revision: "fixture" });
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
