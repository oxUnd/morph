import * as Collapsible from "@radix-ui/react-collapsible";
import { Braces, ChevronRight, Loader2, Minus, TriangleAlert } from "lucide-react";
import { useState } from "react";
import { Markdown } from "@/components/markdown";
import { toolDisplayName } from "@/lib/tool-labels";
import { asRecord, spawnedAgentId, toolOutput, toolSummary } from "@/lib/tool-output";
import { type ToolRun, toolPhase } from "@/lib/tool-presentation";
import { cn, formatMaybeJson } from "@/lib/utils";
import { ToolArtifacts } from "./tool-artifacts";
import { toolIcon } from "./tool-icons";

export function ToolCallCard({ run, onInspect }: { run: ToolRun; onInspect: () => void }) {
  const [open, setOpen] = useState(false);
  const request = run.events.find((event) => toolPhase(event) === "call");
  const streams = run.events.filter((event) => toolPhase(event) === "stream");
  const result = run.events.filter((event) => toolPhase(event) === "result").at(-1);
  const current = result ?? run.events.at(-1);
  if (!current) return null;
  const args = request?.args ?? current.args;
  const name =
    toolDisplayName(run.tool, args) +
    (current.status === "running" && request?.queue ? ` · ${request.queue}` : "");
  const summary =
    run.tool === "spawn_agent"
      ? result?.status === "done"
        ? spawnedAgentId(result.result)
        : ""
      : toolSummary(args);
  const process = streams.map((event) => event.stream || toolOutput(event.result)).join("");
  const output = result ? toolOutput(result.result) || formatMaybeJson(result.result) : "";
  const data = asRecord(result?.result);
  const terminal = [data, asRecord(data.data)].some(
    (value) => typeof value.stdout === "string" || typeof value.stderr === "string",
  );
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
          : toolIcon(run.tool, args);
  const outputClass =
    "max-h-80 overflow-auto whitespace-pre-wrap break-words font-mono text-xs leading-6 [overflow-wrap:anywhere]";
  return (
    <Collapsible.Root
      open={open}
      onOpenChange={(value) => {
        if (value) onInspect();
        setOpen(value);
      }}
      className="min-w-0"
      data-tool-call-id={run.toolCallId || undefined}
    >
      <Collapsible.Trigger asChild>
        <button
          type="button"
          aria-label={`${name} ${label}${summary ? `: ${summary}` : ""}`}
          title={run.tool}
          className="flex min-h-9 w-full items-center gap-2 rounded py-1 text-left text-sm text-muted-foreground hover:text-foreground focus-visible:outline-2 focus-visible:outline-ring"
        >
          <Icon
            aria-hidden="true"
            className={cn(
              "size-3.5 shrink-0",
              current.status === "running"
                ? "animate-spin motion-reduce:animate-none"
                : current.status === "error" && "text-destructive",
            )}
          />
          <span className="shrink-0">{name}</span>
          {summary && (
            <span
              className={cn(
                "min-w-0",
                run.tool === "spawn_agent" ? "break-words [overflow-wrap:anywhere]" : "truncate",
              )}
              title={summary}
            >
              {summary}
            </span>
          )}
          <span className="sr-only">{label}</span>
          <span
            role="img"
            aria-label="Tool call parameters"
            title={`${run.tool} parameters\n${request ? formatMaybeJson(request.args) || "Parameters unavailable." : "Parameters unavailable."}`}
            className="inline-flex size-4 shrink-0 items-center justify-center text-muted-foreground/70 hover:text-foreground"
          >
            <Braces aria-hidden="true" className="size-2.5" />
          </span>
          <ChevronRight
            aria-hidden="true"
            className={cn("size-3.5 shrink-0", open && "rotate-90")}
          />
        </button>
      </Collapsible.Trigger>
      <Collapsible.Content className="min-w-0 pb-2 pl-5">
        {process && !output.includes(process) && <pre className={outputClass}>{process}</pre>}
        {result ? (
          <section aria-label="Result" className="min-w-0 text-sm leading-6">
            {terminal || !toolOutput(result.result) ? (
              <pre className={outputClass}>{output || "No output returned."}</pre>
            ) : (
              <Markdown content={output} />
            )}
          </section>
        ) : (
          !process && (
            <p className="py-1 text-xs text-muted-foreground">
              {current.status === "running"
                ? "Waiting for tool output…"
                : "Tool stopped before a result was received."}
            </p>
          )
        )}
        {!!run.artifacts.length && <ToolArtifacts items={run.artifacts} tool={run.tool} />}
      </Collapsible.Content>
    </Collapsible.Root>
  );
}
