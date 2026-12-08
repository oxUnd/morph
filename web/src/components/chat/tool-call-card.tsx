import * as Collapsible from "@radix-ui/react-collapsible";
import { Check, ChevronRight, Loader2, Minus, TriangleAlert } from "lucide-react";
import { useEffect, useState } from "react";
import { CodeBlock } from "@/components/ui/code-block";
import { asRecord, toolOutput, toolSummary } from "@/lib/tool-output";
import { type ArtifactItem, type ToolItem, toolPhase } from "@/lib/tool-presentation";
import { cn, formatMaybeJson, shortId } from "@/lib/utils";
import { ToolArtifacts } from "./tool-artifacts";

export function ToolCallCard({
  item,
  events = [item],
  args = item.args,
  artifacts = [],
  continuation = false,
  onInspect,
}: {
  item: ToolItem;
  events?: ToolItem[];
  args?: unknown;
  artifacts?: ArtifactItem[];
  continuation?: boolean;
  onInspect: () => void;
}) {
  const phase = toolPhase(item);
  const [open, setOpen] = useState(
    (phase === "stream" && item.status === "running") || item.status === "error",
  );
  const [inspecting, setInspecting] = useState(false);
  useEffect(() => {
    if (!inspecting)
      setOpen((phase === "stream" && item.status === "running") || item.status === "error");
  }, [phase, item.status, inspecting]);
  const outputs = events.flatMap((event) => {
    const text = toolOutput(event.result) || event.stream || "";
    return text ? [{ id: event.id, text, phase: toolPhase(event) }] : [];
  });
  const hasArguments =
    events.some((event) => toolPhase(event) === "call") ||
    typeof args === "string" ||
    Object.keys(asRecord(args)).length > 0;
  const summary = toolSummary(args);
  const Icon =
    phase === "call"
      ? ChevronRight
      : item.status === "running"
        ? Loader2
        : item.status === "error"
          ? TriangleAlert
          : item.status === "stopped"
            ? Minus
            : Check;
  return (
    <Collapsible.Root
      open={open}
      onOpenChange={(expanded) => {
        setInspecting(true);
        onInspect();
        setOpen(expanded);
      }}
      className="min-w-0 py-1.5"
      data-tool-call-id={item.toolCallId || undefined}
    >
      <Collapsible.Trigger asChild>
        <button
          type="button"
          className="flex w-full items-start gap-2 rounded py-1 text-left text-xs outline-none hover:bg-muted/50 focus-visible:ring-2 focus-visible:ring-ring"
        >
          <Icon
            className={cn(
              "mt-0.5 size-3.5 shrink-0",
              item.status === "running" && phase !== "call"
                ? "animate-spin text-primary"
                : item.status === "error"
                  ? "text-destructive"
                  : "text-muted-foreground",
            )}
          />
          <span className="min-w-0 flex-1">
            <span className="font-medium">{item.tool}</span>
            <span className="ml-2 text-muted-foreground">
              {phase === "call" ? "Call" : phase === "result" ? "Result" : "Live output"}
            </span>
            {continuation && item.toolCallId && (
              <span
                className="ml-2 text-[11px] text-muted-foreground"
                title={`Continuation of tool call ${item.toolCallId}`}
              >
                #{shortId(item.toolCallId)}
              </span>
            )}
            {summary && (
              <span className="mt-1 block truncate font-mono text-[11px] text-muted-foreground">
                {summary}
              </span>
            )}
          </span>
          <span className="sr-only">
            {phase === "call"
              ? "Requested"
              : item.status === "running"
                ? "Running"
                : item.status === "done"
                  ? "Done"
                  : item.status === "stopped"
                    ? "Stopped"
                    : "Failed"}
          </span>
          <ChevronRight
            className={cn("mt-0.5 size-3.5 shrink-0 text-muted-foreground", open && "rotate-90")}
          />
        </button>
      </Collapsible.Trigger>
      <Collapsible.Content className="ml-5 min-w-0 pt-1">
        {hasArguments && (
          <details className="my-2 text-[11px] text-muted-foreground">
            <summary className="cursor-pointer rounded py-1">Arguments</summary>
            <CodeBlock label="Arguments" value={formatMaybeJson(args)} />
          </details>
        )}
        {outputs.map((output) => (
          <CodeBlock
            key={output.id}
            label={output.phase === "stream" ? "Live output" : "Output"}
            value={output.text}
          />
        ))}
        {!outputs.length && item.status === "running" && phase !== "call" ? (
          <p className="py-2 text-xs text-muted-foreground">Waiting for tool output…</p>
        ) : null}
        {item.result !== undefined && (
          <details className="my-2 text-[11px] text-muted-foreground">
            <summary className="cursor-pointer rounded py-1">Full result</summary>
            <CodeBlock label="Full result" value={formatMaybeJson(item.result)} />
          </details>
        )}
      </Collapsible.Content>
      {!!artifacts.length && <ToolArtifacts items={artifacts} tool={item.tool} />}
    </Collapsible.Root>
  );
}
