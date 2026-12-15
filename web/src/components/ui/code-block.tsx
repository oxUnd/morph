import { Check, Copy } from "lucide-react";
import { useState } from "react";
import { Button } from "@/components/ui/button";
import { msg, useMessages } from "@/i18n";
import { cn } from "@/lib/utils";
import { HighlightedCode } from "./highlighted-code";

export function CodeBlock({
  value,
  label = msg("common.output"),
  language,
  className,
  variant = "output",
  fill = false,
}: {
  value: string;
  label?: string;
  language?: string;
  className?: string;
  variant?: "output" | "document";
  fill?: boolean;
}) {
  const t = useMessages();

  const [copied, setCopied] = useState(false);
  const [expanded, setExpanded] = useState(false);
  const lines = value.split("\n");
  const long = variant === "output" && (lines.length > 12 || value.length > 1600);
  const preview = long && !expanded ? lines.slice(0, 12).join("\n").slice(0, 1600) : value;
  return (
    <div
      className={cn(
        "min-w-0 overflow-hidden border border-border bg-muted",
        fill ? "flex h-full min-h-0 flex-col border-0" : "my-2 rounded",
        className,
      )}
    >
      <div className="flex min-w-0 shrink-0 items-center justify-between gap-2 border-b border-border px-3 py-1 text-caption text-muted-foreground">
        <span className="min-w-0 truncate" title={label}>
          {label}
        </span>
        <Button
          aria-label={t("common.copyWithValue", { 0: label.toLowerCase() })}
          variant="ghost"
          size="icon-xs"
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
      <section
        aria-label={fill ? t("files.contents", { 0: label }) : undefined}
        tabIndex={fill ? 0 : undefined}
        className={cn(
          "min-w-0 overflow-auto",
          fill ? "min-h-0 flex-1" : variant === "output" && "max-h-[560px]",
        )}
      >
        <pre className="!m-0 !overflow-visible !border-0 !bg-transparent p-3 font-mono text-xs leading-6 text-foreground">
          <HighlightedCode
            documentMode={variant === "document"}
            value={preview}
            language={language}
          />
        </pre>
      </section>
      {long && (
        <button
          className="w-full border-t border-border bg-muted/50 px-3 py-1.5 text-left text-caption text-primary hover:bg-muted"
          type="button"
          onClick={() => setExpanded(!expanded)}
        >
          {expanded ? t("common.showLess") : t("common.showFullOutputLines", { 0: lines.length })}
        </button>
      )}
    </div>
  );
}
