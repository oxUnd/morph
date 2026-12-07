import { ArrowDown, Check, ChevronRight, Copy } from "lucide-react";
import { useEffect, useId, useRef, useState } from "react";
import { Button } from "@/components/ui/button";
import { cn } from "@/lib/utils";
import { WorkingIndicator } from "./working-indicator";

function ReasoningText({
  text,
  streaming,
  label,
}: {
  text: string;
  streaming: boolean;
  label: string;
}) {
  const latest = useRef(text);
  latest.current = text;
  const [buffered, setBuffered] = useState(text);
  const readerRef = useRef<HTMLElement>(null);
  const [copied, setCopied] = useState(false);
  const [copyError, setCopyError] = useState(false);
  const copyTimer = useRef<ReturnType<typeof setTimeout> | null>(null);
  useEffect(() => {
    if (!streaming) return;
    const timer = window.setInterval(() => setBuffered(latest.current), 250);
    return () => window.clearInterval(timer);
  }, [streaming]);
  useEffect(
    () => () => {
      if (copyTimer.current !== null) clearTimeout(copyTimer.current);
    },
    [],
  );

  return (
    <div className="mt-2 overflow-hidden rounded border border-border bg-muted/20">
      <section
        ref={readerRef}
        aria-label={`${label} text`}
        // biome-ignore lint/a11y/noNoninteractiveTabindex: the bounded reader needs keyboard scrolling
        tabIndex={0}
        className="max-h-64 overflow-y-auto overscroll-contain px-3 py-2 text-sm leading-6 text-muted-foreground outline-none focus-visible:ring-2 focus-visible:ring-inset focus-visible:ring-ring sm:max-h-80"
      >
        <p className="max-w-[75ch] whitespace-pre-wrap break-words [overflow-wrap:anywhere]">
          {streaming ? buffered : text}
        </p>
      </section>
      <div className="flex items-center justify-between gap-2 border-t border-border px-2 py-1">
        <Button
          variant="ghost"
          size="sm"
          className="h-7 text-[11px] text-muted-foreground"
          onClick={() => {
            const reader = readerRef.current;
            if (reader) reader.scrollTop = reader.scrollHeight;
          }}
        >
          <ArrowDown className="size-3" />
          Jump to latest
        </Button>
        <Button
          variant="ghost"
          size="sm"
          className="h-7 text-[11px] text-muted-foreground"
          aria-label={`Copy ${label.toLowerCase()}`}
          onClick={async () => {
            try {
              await navigator.clipboard.writeText(text);
              setCopyError(false);
              setCopied(true);
              if (copyTimer.current !== null) clearTimeout(copyTimer.current);
              copyTimer.current = setTimeout(() => setCopied(false), 1400);
            } catch {
              setCopied(false);
              setCopyError(true);
            }
          }}
        >
          {copied ? <Check className="size-3" /> : <Copy className="size-3" />}
          {copyError ? "Could not copy" : copied ? "Copied" : "Copy"}
        </Button>
      </div>
    </div>
  );
}

export function ReasoningBlock({
  text,
  source,
  streaming,
  onInspect,
}: {
  text: string;
  source: "thought" | "reasoning";
  streaming: boolean;
  onInspect: () => void;
}) {
  const [open, setOpen] = useState(false);
  const id = useId();
  const label = source === "thought" ? "Working" : "Reasoning";
  return (
    <div className="min-w-0 py-1">
      <button
        type="button"
        aria-label={streaming ? `${label} In progress` : label}
        aria-expanded={open}
        aria-controls={id}
        className="flex w-full items-center gap-2 rounded py-1 text-left text-xs leading-6 text-muted-foreground hover:text-foreground focus-visible:outline-2 focus-visible:outline-ring"
        onClick={() => {
          if (!open) onInspect();
          setOpen(!open);
        }}
      >
        <ChevronRight className={cn("size-3.5 shrink-0", open && "rotate-90")} />
        {streaming && source === "thought" ? <WorkingIndicator /> : <span>{label}</span>}
        {streaming && source === "reasoning" && <span className="text-[11px]">In progress</span>}
      </button>
      <div id={id} hidden={!open}>
        {open && <ReasoningText text={text} streaming={streaming} label={label} />}
      </div>
    </div>
  );
}
