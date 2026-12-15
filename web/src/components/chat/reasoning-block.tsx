import { Brain, ChevronRight, MessageSquareText, ScanSearch } from "lucide-react";
import { memo, useCallback, useId, useLayoutEffect, useRef, useState } from "react";
import { msg } from "@/i18n";
import { cn } from "@/lib/utils";

const processNotes = {
  reasoning: {
    get label() {
      return msg("common.reasoning");
    },
    Icon: Brain,
  },
  thought: {
    get label() {
      return msg("common.thinking");
    },
    Icon: MessageSquareText,
  },
  reflection: {
    get label() {
      return msg("common.reflection");
    },
    Icon: ScanSearch,
  },
} as const;

export const ReasoningBlock = memo(function ReasoningBlock({
  text,
  source,
  streaming,
  onInspect,
}: {
  text: string;
  source: keyof typeof processNotes;
  streaming: boolean;
  onInspect: () => void;
}) {
  const [open, setOpen] = useState(false);
  const id = useId();
  const { label, Icon } = processNotes[source];
  const preview = useRef<HTMLSpanElement>(null);
  const [overflow, setOverflow] = useState(false);
  const summary = text.trim();
  const multiline = /[\r\n]/.test(summary);
  const measure = useCallback(() => {
    const line = preview.current;
    if (!open && line?.clientWidth) setOverflow(line.scrollWidth > line.clientWidth);
  }, [open]);
  useLayoutEffect(() => {
    const line = preview.current;
    if (!line || typeof ResizeObserver === "undefined") return;
    const observer = new ResizeObserver(measure);
    observer.observe(line);
    return () => observer.disconnect();
  }, [measure]);
  useLayoutEffect(() => {
    if (summary && !multiline) measure();
  }, [measure, summary, multiline]);
  const expandable = multiline || overflow || open;
  return (
    <div className="relative flex min-w-0 items-start gap-2 py-1.5 pr-6 text-sm leading-6 text-muted-foreground">
      <Icon aria-label={label} role="img" className="mt-1.5 size-3.5 shrink-0" />
      <span
        id={id}
        ref={preview}
        className={cn(
          "min-w-0 flex-1",
          open ? "whitespace-pre-wrap [overflow-wrap:anywhere]" : "truncate",
        )}
      >
        {summary}
      </span>
      {expandable && (
        <button
          type="button"
          aria-label={streaming ? msg("chat.inProgress", { 0: label }) : label}
          aria-expanded={open}
          aria-controls={id}
          className={cn(
            "absolute right-0 top-1.5 flex size-6 items-center justify-center rounded hover:text-foreground focus-visible:outline-2 focus-visible:outline-ring",
            !open && "w-full justify-end pr-1",
          )}
          onClick={() => {
            if (!open) onInspect();
            setOpen(!open);
          }}
        >
          <ChevronRight aria-hidden="true" className={cn("size-3.5", open && "rotate-90")} />
        </button>
      )}
    </div>
  );
});
