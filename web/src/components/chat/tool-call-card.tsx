import * as Collapsible from "@radix-ui/react-collapsible";
import { Check, ChevronRight, Loader2, Minus, TriangleAlert } from "lucide-react";
import { useEffect, useState } from "react";
import { CodeBlock } from "@/components/ui/code-block";
import type { StreamItem } from "@/lib/stream-reducer";
import { toolOutput, toolSummary } from "@/lib/tool-output";
import { cn, formatMaybeJson } from "@/lib/utils";

type ToolItem = Extract<StreamItem, { kind: "tool" }>;
export function ToolCallCard({ item, onInspect }: { item: ToolItem; onInspect: () => void }) {
  const [open, setOpen] = useState(item.status === "running" || item.status === "error");
  const [inspecting, setInspecting] = useState(false);
  useEffect(() => {
    if (!inspecting) setOpen(item.status === "running" || item.status === "error");
  }, [item.status, inspecting]);
  const output = toolOutput(item.result) || item.stream || "";
  const summary = toolSummary(item.args);
  const Icon =
    item.status === "running"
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
    >
      <Collapsible.Trigger asChild>
        <button
          type="button"
          className="flex w-full items-start gap-2 rounded py-1 text-left text-xs outline-none hover:bg-muted/50 focus-visible:ring-2 focus-visible:ring-ring"
        >
          <Icon
            className={cn(
              "mt-0.5 size-3.5 shrink-0",
              item.status === "running"
                ? "animate-spin text-primary"
                : item.status === "error"
                  ? "text-destructive"
                  : "text-muted-foreground",
            )}
          />
          <span className="min-w-0 flex-1">
            <span className="font-medium">{item.tool}</span>
            {summary && (
              <span className="mt-1 block truncate font-mono text-[11px] text-muted-foreground">
                {summary}
              </span>
            )}
          </span>
          <span
            className={cn(
              "mt-0.5 shrink-0 text-[11px]",
              item.status === "error" ? "text-destructive" : "text-muted-foreground",
            )}
          >
            {item.status === "running"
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
        {output ? (
          <CodeBlock label={item.status === "running" ? "Live output" : "Output"} value={output} />
        ) : item.status === "running" ? (
          <p className="py-2 text-xs text-muted-foreground">Waiting for tool output…</p>
        ) : null}
        <details className="my-2 text-[11px] text-muted-foreground">
          <summary className="cursor-pointer rounded py-1">Arguments and full result</summary>
          <CodeBlock label="Arguments" value={formatMaybeJson(item.args)} />
          {item.result !== undefined && (
            <CodeBlock label="Full result" value={formatMaybeJson(item.result)} />
          )}
        </details>
      </Collapsible.Content>
    </Collapsible.Root>
  );
}
