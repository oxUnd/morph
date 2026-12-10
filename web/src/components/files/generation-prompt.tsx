import * as Popover from "@radix-ui/react-popover";
import { Check, CircleHelp, Copy, RotateCw, X } from "lucide-react";
import { useEffect, useId, useRef, useState } from "react";
import { Button } from "@/components/ui/button";
import { errorMessage } from "@/lib/api";
import { useFileManager } from "@/lib/file-context";
import type { ManagedFile } from "@/lib/files";

export function GenerationPrompt({ file }: { file: ManagedFile }) {
  const manager = useFileManager();
  const titleId = useId();
  const [open, setOpen] = useState(false);
  const [copied, setCopied] = useState(false);
  const [retrying, setRetrying] = useState(false);
  const [error, setError] = useState("");
  const pending = useRef(false);
  const prompt = file.generation?.prompt ?? "";
  const available = !!prompt.trim();
  useEffect(() => {
    if (!copied) return;
    const timer = window.setTimeout(() => setCopied(false), 1600);
    return () => window.clearTimeout(timer);
  }, [copied]);
  async function copy() {
    setError("");
    try {
      await navigator.clipboard.writeText(prompt);
      setCopied(true);
    } catch {
      setError("Could not copy. Check clipboard permissions and try again.");
    }
  }
  async function retry() {
    if (!available || !manager?.retryGeneration || pending.current) return;
    pending.current = true;
    setRetrying(true);
    setError("");
    try {
      await manager.retryGeneration(file);
      setOpen(false);
    } catch (cause) {
      setError(errorMessage(cause));
    } finally {
      pending.current = false;
      setRetrying(false);
    }
  }
  return (
    <Popover.Root open={open} onOpenChange={setOpen}>
      <Popover.Trigger asChild>
        <Button variant="ghost" size="icon-sm" aria-label="View generation prompt">
          <CircleHelp className="size-4" />
        </Button>
      </Popover.Trigger>
      <Popover.Portal>
        <Popover.Content
          aria-labelledby={titleId}
          side="top"
          align="start"
          sideOffset={8}
          collisionPadding={12}
          hideWhenDetached
          className="z-50 flex max-h-[min(26rem,var(--radix-popover-content-available-height))] w-[min(28rem,calc(100vw-1.5rem))] max-w-[var(--radix-popover-content-available-width)] flex-col overflow-hidden rounded-xl border border-border bg-popover text-foreground"
        >
          <div className="flex shrink-0 flex-wrap items-center gap-1 border-b border-border px-3 py-2">
            <span id={titleId} className="mr-auto text-sm font-medium">
              Generation prompt
            </span>
            <Button
              type="button"
              variant="ghost"
              size="sm"
              aria-label="Copy generation prompt"
              disabled={!available}
              onClick={() => void copy()}
            >
              {copied ? <Check /> : <Copy />}
              <span aria-live="polite">{copied ? "Copied" : "Copy"}</span>
            </Button>
            <Button
              type="button"
              variant="ghost"
              size="sm"
              aria-label="Retry generation"
              disabled={!available || !manager?.retryGeneration || retrying}
              onClick={() => void retry()}
            >
              <RotateCw />
              {retrying ? "Sending…" : "Retry"}
            </Button>
            <Popover.Close asChild>
              <Button variant="ghost" size="icon-sm" aria-label="Close generation prompt">
                <X />
              </Button>
            </Popover.Close>
          </div>
          {error && (
            <p role="alert" className="shrink-0 break-words px-3 pt-2 text-xs text-destructive">
              {error}
            </p>
          )}
          <div className="min-h-0 overflow-auto overscroll-contain whitespace-pre-wrap break-words p-3 text-sm leading-6 [overflow-wrap:anywhere]">
            {available ? prompt : "The generation prompt is unavailable for this file."}
          </div>
        </Popover.Content>
      </Popover.Portal>
    </Popover.Root>
  );
}
