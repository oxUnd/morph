import { ArrowUp, Loader2, Square } from "lucide-react";
import { useEffect, useRef } from "react";
import { Button } from "@/components/ui/button";
import { Textarea } from "@/components/ui/textarea";

export function Composer({
  value,
  onChange,
  running,
  sending,
  stopping,
  disabled = false,
  onSend,
  onStop,
}: {
  value: string;
  onChange: (value: string) => void;
  running: boolean;
  sending: boolean;
  stopping: boolean;
  disabled?: boolean;
  onSend: (text: string) => Promise<void>;
  onStop: () => Promise<void>;
}) {
  const textareaRef = useRef<HTMLTextAreaElement>(null);
  // biome-ignore lint/correctness/useExhaustiveDependencies: resize on draft changes
  useEffect(() => {
    const textarea = textareaRef.current;
    if (!textarea) return;
    textarea.style.height = "auto";
    textarea.style.height = `${Math.min(textarea.scrollHeight, 180)}px`;
  }, [value]);

  async function submit() {
    if (!value.trim() || sending || stopping || disabled) return;
    try {
      await onSend(value);
    } catch {
      /* The session keeps the draft and displays the failure. */
    }
  }
  return (
    <div>
      <div className="flex items-end gap-2 rounded-md border border-input bg-background p-2 focus-within:border-primary">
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
            disabled={!value.trim() || sending || stopping || disabled}
            onClick={() => void submit()}
          >
            {sending ? <Loader2 className="animate-spin" /> : <ArrowUp />}
            <span className="hidden sm:inline">{running ? "Send feedback" : "Send"}</span>
          </Button>
        </div>
      </div>
      <p className="mt-2 text-[11px] leading-4 text-muted-foreground">
        {running
          ? "Feedback is queued for the next input boundary. You can switch conversations while Morph works."
          : "Enter to send · Shift + Enter for a new line"}
      </p>
    </div>
  );
}
