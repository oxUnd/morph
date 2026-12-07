import { ArrowUp, FileText, Loader2, Square, X } from "lucide-react";
import { useLayoutEffect, useRef } from "react";
import { FileLink } from "@/components/files/file-link";
import { Button } from "@/components/ui/button";
import { Textarea } from "@/components/ui/textarea";
import type { VideoClip } from "@/lib/media-selection";
import type { DraftFile } from "@/lib/message-files";
import type { QuotedReply } from "@/lib/quoted-reply";
import { AttachmentPicker } from "./attachment-picker";

export function Composer({
  value,
  onChange,
  running,
  sending,
  stopping,
  disabled = false,
  onSend,
  onStop,
  files = [],
  onRemoveFile,
  focusVersion = 0,
  uploading = false,
  onUpload,
  quote,
  onRemoveQuote,
}: {
  value: string;
  onChange: (value: string) => void;
  running: boolean;
  sending: boolean;
  stopping: boolean;
  disabled?: boolean;
  onSend: (text: string) => Promise<void>;
  onStop: () => Promise<void>;
  files?: DraftFile[];
  onRemoveFile?: (id: string) => void;
  focusVersion?: number;
  uploading?: boolean;
  onUpload?: (files: File[], clip?: VideoClip) => Promise<void>;
  quote?: QuotedReply | null;
  onRemoveQuote?: () => void;
}) {
  const textareaRef = useRef<HTMLTextAreaElement>(null);
  useLayoutEffect(() => {
    if (focusVersion) textareaRef.current?.focus();
  }, [focusVersion]);
  // biome-ignore lint/correctness/useExhaustiveDependencies: resize on draft changes
  useLayoutEffect(() => {
    const textarea = textareaRef.current;
    if (!textarea) return;
    textarea.style.height = "auto";
    textarea.style.height = `${Math.min(textarea.scrollHeight, 180)}px`;
  }, [value]);

  async function submit() {
    if ((!value.trim() && !files.length && !quote) || sending || stopping || disabled || uploading)
      return;
    try {
      await onSend(value);
    } catch {
      /* The session keeps the draft and displays the failure. */
    }
  }
  return (
    <div>
      {quote && (
        <div className="mb-2 flex min-w-0 gap-3 rounded-lg border border-primary/15 bg-primary/5 px-3 py-2">
          <details className="group/quote min-w-0 flex-1 text-xs">
            <summary className="cursor-pointer text-muted-foreground">
              Quoting Morph's response
              <span className="mt-1 block truncate group-open/quote:hidden">
                {quote.text.split("\n", 1)[0]}
              </span>
            </summary>
            <blockquote className="mt-2 max-h-44 overflow-auto whitespace-pre-wrap break-words border-l-2 border-primary/30 pl-3 leading-6">
              {quote.text}
            </blockquote>
          </details>
          <Button
            variant="ghost"
            size="icon-sm"
            aria-label="Remove quoted response"
            onClick={onRemoveQuote}
          >
            <X />
          </Button>
        </div>
      )}
      {files.length > 0 && (
        <ul aria-label="Attached files" className="mb-2 flex flex-wrap gap-2">
          {files.map(({ id, file }) => (
            <li
              key={id}
              className="flex min-w-0 max-w-full items-center gap-2 rounded border border-border bg-background px-2 py-1 text-xs"
            >
              <FileText className="size-3.5 shrink-0 text-muted-foreground" />
              <FileLink reference={file}>{file.name}</FileLink>
              <Button
                type="button"
                variant="ghost"
                size="icon-sm"
                className="size-6 shrink-0"
                aria-label={`Remove ${file.name}`}
                onClick={() => onRemoveFile?.(id)}
              >
                <X className="size-3" />
              </Button>
            </li>
          ))}
        </ul>
      )}
      <div className="flex items-end gap-2 rounded-md border border-input bg-input-background p-2 focus-within:border-ring focus-within:ring-2 focus-within:ring-ring">
        <Textarea
          ref={textareaRef}
          aria-label={running ? "Feedback for current turn" : "Message"}
          className="min-h-[38px] flex-1 resize-none border-0 bg-transparent px-2 py-2 text-sm leading-6 shadow-none focus-visible:ring-0"
          disabled={disabled}
          placeholder={running ? "Add a correction or more context…" : "Message Morph…"}
          rows={1}
          value={value}
          onChange={(event) => onChange(event.target.value)}
          onKeyDown={(event) => {
            if (event.key === "Enter" && !event.shiftKey && !event.nativeEvent.isComposing) {
              event.preventDefault();
              void submit();
            }
          }}
        />
        <div className="mb-1 flex shrink-0 gap-1.5">
          {onUpload && <AttachmentPicker disabled={disabled || uploading} onUpload={onUpload} />}
          {running && (
            <Button
              aria-label={stopping ? "Stopping" : "Stop"}
              variant="outline"
              size="sm"
              disabled={stopping}
              onClick={() => void onStop()}
            >
              {stopping ? <Loader2 className="animate-spin" /> : <Square className="size-3" />}
              <span className="hidden sm:inline">{stopping ? "Stopping" : "Stop"}</span>
              <span className="sr-only sm:hidden">Stop</span>
            </Button>
          )}
          <Button
            size="sm"
            aria-label={running ? "Send feedback" : "Send message"}
            disabled={
              (!value.trim() && !files.length && !quote) ||
              sending ||
              stopping ||
              disabled ||
              uploading
            }
            onClick={() => void submit()}
          >
            {sending ? <Loader2 className="animate-spin" /> : <ArrowUp />}
            <span className="hidden sm:inline">{running ? "Send feedback" : "Send"}</span>
          </Button>
        </div>
      </div>
      {uploading && (
        <p role="status" className="mt-2 text-xs text-muted-foreground">
          Uploading attachments…
        </p>
      )}
      <p className="mt-2 text-[11px] leading-4 text-muted-foreground">
        {running
          ? "Feedback is queued for the next input boundary. You can switch conversations while Morph works."
          : "Enter to send · Shift + Enter for a new line"}
      </p>
    </div>
  );
}
