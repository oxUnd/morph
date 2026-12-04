import { Check, Copy } from "lucide-react";
import { useState } from "react";
import { Button } from "@/components/ui/button";
import { cn } from "@/lib/utils";

export function CodeBlock({
  value,
  label = "Output",
  className,
}: {
  value: string;
  label?: string;
  className?: string;
}) {
  const [copied, setCopied] = useState(false);
  const [expanded, setExpanded] = useState(false);
  const lines = value.split("\n");
  const long = lines.length > 12 || value.length > 1600;
  const preview = long && !expanded ? lines.slice(0, 12).join("\n").slice(0, 1600) : value;
  return (
    <div
      className={cn(
        "my-2 min-w-0 overflow-hidden rounded border border-border bg-background",
        className,
      )}
    >
      <div className="flex items-center justify-between gap-2 border-b border-border px-3 py-1 text-[11px] text-muted-foreground">
        <span>{label}</span>
        <Button
          aria-label={`Copy ${label.toLowerCase()}`}
          variant="ghost"
          size="icon-sm"
          className="size-6"
          onClick={async () => {
            try {
              await navigator.clipboard.writeText(value);
              setCopied(true);
              window.setTimeout(() => setCopied(false), 1400);
            } catch {
              setCopied(false);
            }
          }}
        >
          {copied ? <Check /> : <Copy />}
        </Button>
      </div>
      <pre className="!m-0 max-h-[560px] overflow-auto !border-0 !bg-transparent p-3 font-mono text-xs leading-6 text-foreground">
        <code>{preview}</code>
      </pre>
      {long && (
        <button
          className="w-full border-t border-border bg-muted/50 px-3 py-1.5 text-left text-[11px] text-primary hover:bg-muted"
          type="button"
          onClick={() => setExpanded(!expanded)}
        >
          {expanded ? "Show less" : `Show full output (${lines.length} lines)`}
        </button>
      )}
    </div>
  );
}
