import { ArrowUp, Loader2, Square, X } from "lucide-react";
import { type ClipboardEvent, useState } from "react";
import { Button } from "@/components/ui/button";
import { useMessages } from "@/i18n";
import { errorMessage } from "@/lib/api";
import type { DraftResource } from "@/lib/input-resources";
import type { VideoClip } from "@/lib/media-selection";
import { AttachmentUploadError, type DraftFile } from "@/lib/message-files";
import type { QuotedReply } from "@/lib/quoted-reply";
import { AttachmentPicker } from "./attachment-picker";
import { ComposerAttachments } from "./composer-attachments";
import { FileMentionInput } from "./file-mention-input";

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
  resources = [],
  onRemoveResource,
  onRemoveFile,
  focusVersion = 0,
  uploading = false,
  onUpload,
  quote,
  onRemoveQuote,
  sessionId,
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
  resources?: DraftResource[];
  onRemoveResource?: (id: string) => void;
  onRemoveFile?: (id: string) => void;
  focusVersion?: number;
  uploading?: boolean;
  onUpload?: (files: File[], clip?: VideoClip) => Promise<void>;
  quote?: QuotedReply | null;
  onRemoveQuote?: () => void;
  sessionId?: string;
}) {
  const t = useMessages();

  const [pasteFailure, setPasteFailure] = useState<{ message: string; files: File[] } | null>(null);

  async function uploadPastedImages(files: File[]) {
    if (!onUpload) return;
    try {
      await onUpload(files);
    } catch (failure) {
      const remaining = failure instanceof AttachmentUploadError ? failure.remaining : files;
      setPasteFailure((current) => ({
        message: errorMessage(failure),
        files: [...(current?.files ?? []), ...remaining],
      }));
    }
  }

  function paste(event: ClipboardEvent<HTMLDivElement>) {
    if (disabled || !onUpload) return;
    const clipboard = event.clipboardData;
    let images = Array.from(clipboard.files).filter((file) => file.type.startsWith("image/"));
    if (!images.length) {
      images = Array.from(clipboard.items)
        .filter((item) => item.kind === "file" && item.type.startsWith("image/"))
        .map((item) => item.getAsFile())
        .filter((file): file is File => file !== null);
    }
    if (!images.length) return;
    if (!clipboard.getData("text/plain")) event.preventDefault();
    void uploadPastedImages(images);
  }

  async function submit() {
    if (
      (!value.trim() && !files.length && !resources.length && !quote) ||
      sending ||
      stopping ||
      disabled ||
      uploading
    )
      return;
    try {
      await onSend(value);
    } catch {
      /* The session keeps the draft and displays the failure. */
    }
  }
  return (
    <div className="@container/composer min-w-0">
      {quote && (
        <div className="mb-2 flex min-w-0 gap-3 rounded-lg border border-primary/15 bg-primary/5 px-3 py-2">
          <details className="group/quote min-w-0 flex-1 text-xs">
            <summary className="cursor-pointer text-muted-foreground">
              {t("chat.quotingMorphSResponse")}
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
            aria-label={t("chat.removeQuotedResponse")}
            onClick={onRemoveQuote}
          >
            <X />
          </Button>
        </div>
      )}
      <ComposerAttachments
        files={files}
        resources={resources}
        sessionId={sessionId}
        onRemove={(id) => {
          if (resources.some((entry) => entry.id === id)) onRemoveResource?.(id);
          else onRemoveFile?.(id);
        }}
      />
      <div className="flex items-end gap-2 rounded-md border border-input bg-input-background p-2 focus-within:border-ring focus-within:ring-2 focus-within:ring-ring">
        <FileMentionInput
          sessionId={sessionId}
          files={files}
          resources={resources}
          running={running}
          focusVersion={focusVersion}
          disabled={disabled}
          value={value}
          onChange={onChange}
          onPaste={paste}
          onSubmit={() => void submit()}
        />
        <div className="mb-1 flex shrink-0 gap-1.5">
          {onUpload && <AttachmentPicker disabled={disabled || uploading} onUpload={onUpload} />}
          {running && (
            <Button
              aria-label={stopping ? t("common.stoppingLabel") : t("common.stop")}
              variant="outline"
              size="sm"
              disabled={stopping}
              onClick={() => void onStop()}
            >
              {stopping ? <Loader2 className="animate-spin" /> : <Square className="size-3" />}
              <span className="hidden @min-[480px]/composer:inline">
                {stopping ? t("common.stoppingLabel") : t("common.stop")}
              </span>
            </Button>
          )}
          <Button
            size="sm"
            aria-label={running ? t("common.sendFeedback") : t("common.sendMessage")}
            disabled={
              (!value.trim() && !files.length && !resources.length && !quote) ||
              sending ||
              stopping ||
              disabled ||
              uploading
            }
            onClick={() => void submit()}
          >
            {sending ? <Loader2 className="animate-spin" /> : <ArrowUp />}
            <span className="hidden @min-[480px]/composer:inline">
              {running ? t("common.sendFeedback") : t("common.send")}
            </span>
          </Button>
        </div>
      </div>
      {uploading && (
        <p role="status" className="mt-2 text-xs text-muted-foreground">
          {t("chat.uploadingAttachments")}
        </p>
      )}
      {pasteFailure && (
        <div
          role="alert"
          className="mt-2 flex flex-wrap items-center gap-2 text-xs text-destructive"
        >
          <span className="min-w-0 flex-1 break-words">
            {t("chat.pastedImagesCouldNotBeAttached")} {pasteFailure.message}
          </span>
          <Button
            variant="outline"
            size="sm"
            disabled={disabled || uploading}
            onClick={() => {
              const files = pasteFailure.files;
              setPasteFailure(null);
              void uploadPastedImages(files);
            }}
          >
            {t("common.retryUpload")}
          </Button>
          <Button
            variant="ghost"
            size="icon-sm"
            aria-label={t("chat.discardFailedPastedImages")}
            onClick={() => setPasteFailure(null)}
          >
            <X />
          </Button>
        </div>
      )}
      <p className="mt-2 text-caption leading-4 text-muted-foreground">
        {running
          ? t("chat.feedbackIsQueuedForTheNextInputBoundary")
          : t("chat.enterToSendShiftEnterForANew")}
      </p>
    </div>
  );
}
