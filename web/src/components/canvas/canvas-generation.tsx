import { ArrowUpRight, ChevronDown, ChevronRight, Flag, RotateCcw, Square } from "lucide-react";
import { useEffect, useId, useRef, useState, useSyncExternalStore } from "react";
import { Markdown } from "@/components/markdown";
import { useSessionStreams } from "@/hooks/use-session-stream";
import { useCanvas } from "@/lib/canvas-context";
import {
  canvasReferenceLabel,
  chooseVersion,
  currentVersion,
  type CanvasGeneration as Generation,
  generationVersions,
  versionFile,
} from "@/lib/canvas-creative";
import type { CanvasStore } from "@/lib/canvas-store";
import { cn } from "@/lib/utils";
import { CanvasButton as Button } from "./canvas-button";
import { CanvasFile } from "./canvas-file";
import { OutputPreview, promptHints } from "./canvas-prompt";
import { CanvasTextarea } from "./canvas-textarea";
import { CanvasVersionReview } from "./canvas-versions";

export function CanvasGeneration({
  store,
  node,
  selected,
  onReference,
  fitContent = false,
}: {
  store: CanvasStore;
  node: Generation;
  selected: boolean;
  onReference: (id: string) => void;
  fitContent?: boolean;
}) {
  const runner = useSessionStreams().get(store.sessionId).canvasWorkflow;
  const progress = useSyncExternalStore(runner.subscribe, runner.getSnapshot);
  const shared = useCanvas()?.shared;
  const document = store.getSnapshot().document;
  const step = progress.steps.find((step) => step.node_id === node.id);
  const participating =
    progress.running &&
    (progress.steps.length
      ? !!step && !["completed", "reused", "cancelled", "failed", "blocked"].includes(step.status)
      : true);
  const readonly = store.getSnapshot().role === "viewer" || node.locked || participating;
  const canRun = store.getSnapshot().role === "owner" && !shared;
  const versions = generationVersions(document, node);
  const current = currentVersion(document, node);
  const file = versionFile(document, current);
  const inputs = (document.edges ?? [])
    .filter((edge) => edge.target === node.id)
    .flatMap((edge) => document.items.find((item) => item.id === edge.source) ?? []);
  const referenceLabels = inputs.map(canvasReferenceLabel);
  const prompt = useRef<HTMLTextAreaElement>(null);
  const controlsId = useId();
  const [detailsOpen, setDetailsOpen] = useState<boolean | null>(null);
  const expanded = detailsOpen ?? !current;
  const running =
    progress.running && (progress.current === node.id || progress.active.includes(node.id));
  const branchStop = !!step && step.agent_id !== "/root";
  const stopLabel = branchStop ? "Stop this branch" : "Stop entire workflow";
  const error = step?.error || node.error;
  const depth = node.settings?.operation === "depth";
  const queue = step?.agent_id ? progress.queues?.[step.agent_id]?.text : undefined;
  const status = running
    ? (queue ?? (depth ? "Extracting depth…" : "Generating…"))
    : step?.status === "cancelled"
      ? "Branch stopped"
      : error
        ? "Generation failed"
        : node.status === "running"
          ? "Generating…"
          : node.status === "stale"
            ? "Direction changed"
            : current
              ? `Version ${versions.findIndex((version) => version.id === current.id) + 1} of ${versions.length}`
              : "Ready to create";
  useEffect(() => {
    if (selected && !node.prompt) {
      setDetailsOpen(true);
    }
  }, [selected, node.prompt]);
  // Only a newly mounted, selected step should take keyboard focus.
  const focusOnMount = useRef(selected && !node.prompt);
  useEffect(() => {
    if (focusOnMount.current && expanded) {
      focusOnMount.current = false;
      prompt.current?.focus({ preventScroll: true });
    }
  }, [expanded]);
  return (
    <div
      data-canvas-control
      className={cn(
        "flex min-h-0 min-w-0 max-w-full flex-col rounded-b-xl",
        fitContent ? "shrink-0" : "flex-1 overflow-y-auto overscroll-contain",
      )}
    >
      {current ? (
        <div
          className={cn(
            "relative flex flex-col bg-muted/30",
            fitContent ? "shrink-0" : "min-h-16 flex-1 overflow-auto",
          )}
        >
          {file ? (
            <CanvasFile sessionId={store.sessionId} item={file} fitContent={fitContent} />
          ) : (
            <Markdown
              className="canvas-markdown p-2"
              content={current.text ?? "The referenced result is unavailable."}
            />
          )}
          {current.id === node.final_version && (
            <span className="pointer-events-none absolute right-2 top-2 flex items-center gap-1 rounded bg-card px-2 py-1 text-[10px] text-primary">
              <Flag className="size-3" />
              Final
            </span>
          )}
        </div>
      ) : (
        <OutputPreview modality={node.modality} busy={running || node.status === "running"} />
      )}
      {error && (
        <p
          role={step?.status === "cancelled" ? "status" : "alert"}
          className="max-h-12 shrink-0 overflow-auto px-2 pb-1 text-[10px] text-destructive"
        >
          {error}
        </p>
      )}
      <div
        id={controlsId}
        hidden={!expanded}
        className={cn("min-w-0 max-w-full shrink-0 space-y-2 px-3 pt-3", !expanded && "hidden")}
      >
        {inputs.length > 0 && (
          <details
            aria-label="Creation references"
            className="group/references min-w-0 max-w-full text-[11px] text-muted-foreground"
          >
            <summary
              className="flex min-w-0 cursor-pointer list-none items-center gap-1 rounded outline-none focus-visible:ring-1 focus-visible:ring-ring [&::-webkit-details-marker]:hidden"
              title={referenceLabels.join("\n")}
            >
              <ChevronRight className="size-3 shrink-0 group-open/references:rotate-90" />
              <span className="min-w-0 truncate">
                {inputs.length} reference{inputs.length === 1 ? "" : "s"} ·{" "}
                {referenceLabels.join(", ")}
              </span>
            </summary>
            <ol className="max-h-32 list-decimal space-y-0.5 overflow-y-auto overscroll-contain py-1 pl-5 [overflow-wrap:anywhere]">
              {inputs.map((item, index) => (
                <li key={item.id}>
                  <button
                    type="button"
                    aria-label={`Go to card: ${referenceLabels[index]}`}
                    title="Go to card"
                    className="max-w-full rounded text-left text-primary underline-offset-2 outline-none hover:underline focus-visible:underline focus-visible:ring-1 focus-visible:ring-ring"
                    onClick={() => onReference(item.id)}
                  >
                    {referenceLabels[index]}
                  </button>
                </li>
              ))}
            </ol>
          </details>
        )}
        <CanvasTextarea
          inputRef={prompt}
          aria-label="Generation node prompt"
          disabled={readonly}
          maxLength={20_000}
          value={node.prompt}
          placeholder={current ? "Describe the next change…" : promptHints[node.modality]}
          className="block h-20 w-full resize-none rounded-lg bg-transparent text-[13px] leading-5 caret-primary outline-none placeholder:text-muted-foreground focus-visible:ring-1 focus-visible:ring-ring focus-visible:ring-offset-4 focus-visible:ring-offset-card"
          onText={(text) =>
            store.edit(
              document.items.map((item) =>
                item.id === node.id && item.kind === "generation"
                  ? { ...item, prompt: text }
                  : item,
              ),
              `direction:${node.id}`,
            )
          }
        />
        <div className="flex flex-wrap items-center gap-1 empty:hidden">
          {current && !depth && (
            <Button
              size="sm"
              variant="outline"
              className="text-[10px]"
              disabled={
                !canRun ||
                readonly ||
                progress.running ||
                !node.prompt.trim() ||
                (!!current.file_id && !file)
              }
              onClick={() => void runner.run([node.id], { nodeId: node.id, versionId: current.id })}
            >
              <RotateCcw />
              Revise
            </Button>
          )}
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
      <div className="flex shrink-0 flex-wrap items-center gap-1 px-2.5 py-2">
        <button
          type="button"
          aria-label={expanded ? "Collapse generation controls" : "Expand generation controls"}
          aria-expanded={expanded}
          aria-controls={controlsId}
          title={expanded ? "Collapse generation controls" : "Expand generation controls"}
          className="flex h-7 min-w-8 flex-1 items-center gap-1 rounded text-left text-[11px] text-muted-foreground outline-none hover:text-foreground focus-visible:ring-1 focus-visible:ring-ring [@media(pointer:coarse)]:min-h-9"
          onClick={() => setDetailsOpen(!expanded)}
        >
          {expanded ? (
            <ChevronDown className="size-3 shrink-0" />
          ) : (
            <ChevronRight className="size-3 shrink-0" />
          )}
          <span role="status" className="truncate" title={status}>
            {status}
          </span>
        </button>
        {versions.length > 0 && (
          <CanvasVersionReview store={store} node={node} compact busy={participating} />
        )}
        {running ? (
          <Button
            size={expanded ? "sm" : "icon-sm"}
            variant="outline"
            aria-label={stopLabel}
            title={stopLabel}
            className="h-7 rounded-lg px-2 text-[11px]"
            onClick={() => void runner.cancel(branchStop ? node.id : undefined)}
          >
            <Square />
            {expanded && (branchStop ? "Stop branch" : "Stop workflow")}
          </Button>
        ) : (
          <Button
            size={expanded ? "sm" : "icon-sm"}
            disabled={!canRun || readonly || progress.running || !node.prompt.trim()}
            aria-label={depth ? "Run depth extraction" : `Generate ${node.modality}`}
            title={depth ? "Run depth extraction" : current ? "Generate again" : "Generate"}
            className="h-7 rounded-lg px-2 text-[11px]"
            onClick={() => void runner.run([node.id])}
          >
            {expanded && (depth ? "Extract depth" : current ? "Generate again" : "Generate")}
            <ArrowUpRight />
          </Button>
        )}
      </div>
    </div>
  );
}
