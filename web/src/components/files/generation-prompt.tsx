import * as Popover from "@radix-ui/react-popover";
import { Check, CircleHelp, Copy, RotateCw } from "lucide-react";
import { useEffect, useId, useRef, useState } from "react";
import { Button } from "@/components/ui/button";
import { CloseButton } from "@/components/ui/close-button";
import { PopoverContent } from "@/components/ui/popover";
import { useMessages } from "@/i18n";
import { errorMessage } from "@/lib/api";
import { useFileManager } from "@/lib/file-context";
import type { ManagedFile } from "@/lib/files";
import { FileAction } from "./file-action";

export function GenerationPrompt({ file, viewer }: { file: ManagedFile; viewer?: boolean }) {
  const t = useMessages();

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
      setError(t("chat.couldNotCopyCheckClipboardPermissionsAndTry"));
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
        <FileAction
          icon={CircleHelp}
          viewer={viewer}
          aria-label={t("files.viewGenerationPrompt")}
          label={t("files.generationPrompt")}
        />
      </Popover.Trigger>
      <PopoverContent
        aria-labelledby={titleId}
        side="top"
        align="start"
        hideWhenDetached
        className="flex max-h-[min(26rem,var(--radix-popover-content-available-height))] w-[min(28rem,calc(100vw-1.5rem))] flex-col overflow-hidden"
      >
        <div className="flex shrink-0 flex-wrap items-center gap-1 border-b border-border px-3 py-2">
          <span id={titleId} className="mr-auto text-sm font-medium">
            {t("files.generationPrompt")}
          </span>
          <Button
            type="button"
            variant="ghost"
            size="sm"
            aria-label={t("files.copyGenerationPrompt")}
            disabled={!available}
            onClick={() => void copy()}
          >
            {copied ? <Check /> : <Copy />}
            <span aria-live="polite">{copied ? t("common.copied") : t("common.copy")}</span>
          </Button>
          <Button
            type="button"
            variant="ghost"
            size="sm"
            aria-label={t("files.retryGeneration")}
            disabled={!available || !manager?.retryGeneration || retrying}
            onClick={() => void retry()}
          >
            <RotateCw />
            {retrying ? t("common.sending") : t("common.retry")}
          </Button>
          <Popover.Close asChild>
            <CloseButton aria-label={t("files.closeGenerationPrompt")} />
          </Popover.Close>
        </div>
        {error && (
          <p role="alert" className="shrink-0 break-words px-3 pt-2 text-xs text-destructive">
            {error}
          </p>
        )}
        <div className="min-h-0 overflow-auto overscroll-contain whitespace-pre-wrap break-words p-3 text-sm leading-6 [overflow-wrap:anywhere]">
          {available ? prompt : t("files.theGenerationPromptIsUnavailableForThisFile")}
        </div>
      </PopoverContent>
    </Popover.Root>
  );
}
