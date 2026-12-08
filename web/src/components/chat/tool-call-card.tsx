import * as Collapsible from "@radix-ui/react-collapsible";
import { Check, ChevronRight, Loader2, Minus, TriangleAlert } from "lucide-react";
import { useState } from "react";
import { CodeBlock } from "@/components/ui/code-block";
import { toolOutput, toolSummary } from "@/lib/tool-output";
import { type ToolRun, toolPhase } from "@/lib/tool-presentation";
import { cn, formatMaybeJson } from "@/lib/utils";
import { ToolArtifacts } from "./tool-artifacts";

export function ToolCallCard({ run, onInspect }: { run: ToolRun; onInspect: () => void }) {
  const [expanded, setExpanded] = useState<boolean | null>(null);
  const request = run.events.find((event) => toolPhase(event) === "call");
  const streams = run.events.filter((event) => toolPhase(event) === "stream");
  const result = run.events.filter((event) => toolPhase(event) === "result").at(-1);
  const current = result ?? run.events.at(-1);
  if (!current) return null;
  const open =
    expanded ?? (current.status === "error" || (!!streams.length && current.status === "running"));
  const args = request?.args ?? current.args;
  const summary = toolSummary(args);
  const process = streams.map((event) => event.stream || toolOutput(event.result)).join("");
  const label =
    current.status === "running"
      ? streams.length
        ? "Running"
        : "Requested"
      : current.status === "error"
        ? "Failed"
        : current.status === "stopped"
          ? "Stopped"
          : "Done";
  const Icon =
    current.status === "running"
      ? Loader2
      : current.status === "error"
        ? TriangleAlert
        : current.status === "stopped"
          ? Minus
          : Check;
  return (
    <Collapsible.Root
      open={open}
      onOpenChange={(value) => {
        if (value) onInspect();
        setExpanded(value);
      }}
      className="my-2 min-w-0 overflow-hidden rounded-lg border border-border"
      data-tool-call-id={run.toolCallId || undefined}
    >
      <Collapsible.Trigger asChild>
        <button
          type="button"
          aria-label={`${run.tool} ${label}${summary ? `: ${summary}` : ""}`}
          className="flex w-full items-start gap-2 p-3 text-left text-xs outline-none hover:bg-muted/50 focus-visible:ring-2 focus-visible:ring-inset focus-visible:ring-ring"
        >
          <Icon
            className={cn(
              "mt-0.5 size-3.5 shrink-0",
              current.status === "running"
                ? "animate-spin text-primary motion-reduce:animate-none"
                : current.status === "error"
                  ? "text-destructive"
                  : "text-muted-foreground",
            )}
          />
          <span className="min-w-0 flex-1">
            <span className="font-medium">{run.tool}</span>
            <span className="ml-2 text-muted-foreground">{label}</span>
            {summary && (
              <span
                className="mt-1 block truncate font-mono text-[11px] text-muted-foreground"
                title={summary}
              >
                {summary}
              </span>
            )}
          </span>
          <ChevronRight
            className={cn("mt-0.5 size-3.5 shrink-0 text-muted-foreground", open && "rotate-90")}
          />
        </button>
      </Collapsible.Trigger>
      <Collapsible.Content className="min-w-0 border-t border-border px-3 pb-2">
        {request && (
          <section aria-label="Request">
            <details className="my-2 text-xs text-muted-foreground">
              <summary className="cursor-pointer rounded py-1">Request</summary>
              <CodeBlock label="Arguments" value={formatMaybeJson(args)} />
            </details>
          </section>
        )}
        {process && <CodeBlock label="Process" value={process} />}
        {!result && !process && (
          <p className="py-2 text-xs text-muted-foreground">
            {current.status === "running"
              ? "Waiting for tool output…"
              : "Tool stopped before a result was received."}
          </p>
        )}
        {result && (
          <section aria-label="Result">
            <CodeBlock
              label="Result"
              value={
                toolOutput(result.result) || formatMaybeJson(result.result) || "No output returned."
              }
            />
            <details className="my-2 text-xs text-muted-foreground">
              <summary className="cursor-pointer rounded py-1">Full result</summary>
              <CodeBlock label="Full result" value={formatMaybeJson(result.result)} />
            </details>
          </section>
        )}
      </Collapsible.Content>
      {!!run.artifacts.length && (
        <div className="border-t border-border px-3 py-2">
          <ToolArtifacts items={run.artifacts} tool={run.tool} />
        </div>
      )}
    </Collapsible.Root>
  );
}
