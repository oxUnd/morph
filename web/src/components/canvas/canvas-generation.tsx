import { Flag, Play, RotateCcw, Square } from "lucide-react";
import { useEffect, useRef, useSyncExternalStore } from "react";
import { Button } from "@/components/ui/button";
import { useSessionStreams } from "@/hooks/use-session-stream";
import { useCanvas } from "@/lib/canvas-context";
import {
  chooseVersion,
  currentVersion,
  type CanvasGeneration as Generation,
  generationVersions,
  versionFile,
} from "@/lib/canvas-creative";
import type { CanvasStore } from "@/lib/canvas-store";
import { CanvasFile } from "./canvas-file";
import { CanvasVersionReview } from "./canvas-versions";

export function CanvasGeneration({
  store,
  node,
  selected,
}: {
  store: CanvasStore;
  node: Generation;
  selected: boolean;
}) {
  const runner = useSessionStreams().get(store.sessionId).canvasWorkflow;
  const progress = useSyncExternalStore(runner.subscribe, runner.getSnapshot);
  const shared = useCanvas()?.shared;
  const document = store.getSnapshot().document;
  const readonly = store.getSnapshot().role === "viewer" || node.locked || progress.running;
  const canRun = store.getSnapshot().role === "owner" && !shared;
  const versions = generationVersions(document, node);
  const current = currentVersion(document, node);
  const file = versionFile(document, current);
  const inputs = (document.edges ?? [])
    .filter((edge) => edge.target === node.id)
    .map((edge) => document.items.find((item) => item.id === edge.source));
  const prompt = useRef<HTMLTextAreaElement>(null);
  useEffect(() => {
    if (selected && !node.prompt) prompt.current?.focus();
  }, [selected, node.prompt]);
  return (
    <div
      data-canvas-control
      className="flex min-h-0 flex-1 flex-col overflow-y-auto overscroll-contain rounded-b-lg"
    >
      {current ? (
        <div className="relative flex min-h-16 flex-1 flex-col overflow-auto bg-muted/30">
          {file ? (
            <CanvasFile sessionId={store.sessionId} item={file} />
          ) : (
            <p className="whitespace-pre-wrap break-words p-3 text-xs leading-5">
              {current.text ?? "The referenced result is unavailable."}
            </p>
          )}
          {current.id === node.final_version && (
            <span className="pointer-events-none absolute right-2 top-2 flex items-center gap-1 rounded bg-card px-2 py-1 text-[10px] text-primary">
              <Flag className="size-3" />
              Final
            </span>
          )}
        </div>
      ) : (
        <div className="flex min-h-12 flex-1 items-center justify-center p-3 text-xs text-muted-foreground">
          {node.status === "running"
            ? "Creating your result…"
            : "Describe a direction, then generate."}
        </div>
      )}
      <div className="shrink-0 space-y-2 border-t border-border p-3">
        <p role="status" className="text-[10px] text-muted-foreground">
          {node.status === "running"
            ? "Generating…"
            : node.status === "stale"
              ? "Direction changed · previous result retained"
              : current
                ? `Version ${versions.findIndex((version) => version.id === current.id) + 1} of ${versions.length}`
                : "Ready to create"}
        </p>
        {inputs.length > 0 && (
          <fieldset
            aria-label="Creation references"
            className="truncate text-[10px] text-muted-foreground"
            title={inputs
              .map((item) =>
                item?.kind === "file"
                  ? item.file.name
                  : item?.kind === "note"
                    ? item.text
                    : "Connected step",
              )
              .join(", ")}
          >
            {inputs.length} reference{inputs.length === 1 ? "" : "s"} ·{" "}
            {inputs
              .map((item) =>
                item?.kind === "file"
                  ? item.file.name
                  : item?.kind === "note"
                    ? item.text.slice(0, 28)
                    : "Connected step",
              )
              .join(", ")}
          </fieldset>
        )}
        <textarea
          ref={prompt}
          aria-label="Generation node prompt"
          disabled={readonly}
          maxLength={20_000}
          value={node.prompt}
          placeholder={current ? "Describe the next change…" : "Describe what you want to create…"}
          className="h-16 w-full resize-none rounded-md border border-input bg-background p-2 text-xs outline-none focus-visible:ring-1 focus-visible:ring-ring"
          onChange={(event) =>
            store.edit(
              document.items.map((item) =>
                item.id === node.id && item.kind === "generation"
                  ? { ...item, prompt: event.target.value }
                  : item,
              ),
              `direction:${node.id}`,
            )
          }
        />
        {node.error && (
          <p role="alert" className="max-h-16 overflow-auto text-xs text-destructive">
            {node.error}
          </p>
        )}
        <div className="flex flex-wrap items-center gap-1">
          {progress.running && progress.current === node.id ? (
            <Button size="sm" variant="outline" onClick={() => void runner.cancel()}>
              <Square />
              Stop
            </Button>
          ) : (
            <>
              <Button
                size="sm"
                disabled={!canRun || readonly || !node.prompt.trim()}
                onClick={() => void runner.run([node.id])}
                aria-label={`Generate ${node.modality}`}
              >
                <Play />
                {current ? "Generate again" : "Generate"}
              </Button>
              {current && (
                <Button
                  size="sm"
                  variant="outline"
                  disabled={
                    !canRun || readonly || !node.prompt.trim() || (!!current.file_id && !file)
                  }
                  onClick={() =>
                    void runner.run([node.id], { nodeId: node.id, versionId: current.id })
                  }
                >
                  <RotateCcw />
                  Revise
                </Button>
              )}
            </>
          )}
          {versions.length > 0 && <CanvasVersionReview store={store} node={node} />}
          {current && (
            <Button
              size="icon-sm"
              variant={node.final_version === current.id ? "secondary" : "ghost"}
              aria-label="Mark current version final"
              title="Mark current version final"
              aria-pressed={node.final_version === current.id}
              disabled={readonly || (!!current.file_id && !file)}
              onClick={() => store.change(chooseVersion(document, node.id, current.id, true))}
            >
              <Flag />
            </Button>
          )}
        </div>
        {shared && canRun === false && store.getSnapshot().role === "owner" && (
          <p className="text-[10px] text-muted-foreground">
            Open the conversation to generate and handle approvals.
          </p>
        )}
      </div>
    </div>
  );
}
