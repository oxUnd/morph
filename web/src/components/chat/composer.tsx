import { ArrowUp, AtSign, Loader2, Square, X } from "lucide-react";
import { type ClipboardEvent, useId, useRef, useState } from "react";
import { Button } from "@/components/ui/button";
import { useMessages } from "@/i18n";
import { errorMessage } from "@/lib/api";
import type { DraftResource } from "@/lib/input-resources";
import type { VideoClip } from "@/lib/media-selection";
import { AttachmentUploadError, type DraftFile } from "@/lib/message-files";
import type { QuotedReply } from "@/lib/quoted-reply";
import { AttachmentPicker } from "./attachment-picker";
import { ComposerAttachments } from "./composer-attachments";
import { type FileMentionHandle, FileMentionInput } from "./file-mention-input";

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
  const editor = useRef<FileMentionHandle>(null);
  const hint = useId();
  const sendLabel = running ? t("common.sendFeedback") : t("common.sendMessage");
  const canSend =
    !!(value.trim() || files.length || resources.length || quote) &&
    !sending &&
    !stopping &&
    !disabled &&
    !uploading;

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
    if (!canSend) return;
    try {
      await onSend(value);
    } catch {
      /* The session keeps the draft and displays the failure. */
    }
  }
  return (
    <div className="@container/composer min-w-0">
      <div className="rounded-2xl border border-input/55 bg-input-background p-2.5 transition-colors has-[[role=textbox]:focus]:border-ring motion-reduce:transition-none dark:border-input dark:has-[[role=textbox]:focus]:border-ring">
        {quote && (
          <div className="mb-2 flex min-w-0 items-start gap-3 rounded-xl bg-muted px-3 py-2">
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
        <FileMentionInput
          ref={editor}
          describedBy={hint}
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
        <div className="mt-1 flex flex-wrap items-center gap-1">
          {onUpload && <AttachmentPicker disabled={disabled || uploading} onUpload={onUpload} />}
          <Button
            type="button"
            variant="ghost"
            size="sm"
            className="gap-1.5 rounded-lg px-2 text-muted-foreground"
            aria-label={t("chat.mentionAResource")}
            aria-haspopup="listbox"
            title={t("chat.mentionAResource")}
            disabled={disabled}
            onMouseDown={(event) => event.preventDefault()}
            onClick={() => editor.current?.openPicker()}
          >
            <AtSign />
            <span className="hidden @min-[420px]/composer:inline">
              {t("chat.mentionAResource")}
            </span>
          </Button>
          <div className="ml-auto flex items-center gap-2">
            {running ? (
              <Button
                type="button"
                title={stopping ? t("common.stoppingLabel") : t("common.stop")}
                aria-label={stopping ? t("common.stoppingLabel") : t("common.stop")}
                variant="outline"
                size="sm"
                className="rounded-full"
                disabled={stopping}
                onClick={() => void onStop()}
              >
                {stopping ? <Loader2 className="animate-spin" /> : <Square className="size-3" />}
                <span className="hidden @min-[480px]/composer:inline">
                  {stopping ? t("common.stoppingLabel") : t("common.stop")}
                </span>
              </Button>
            ) : (
              <span
                id={hint}
                className="sr-only text-caption text-muted-foreground @min-[560px]/composer:not-sr-only [@media(pointer:coarse)]:hidden"
              >
                {t("chat.enterToSendShiftEnterForANew")}
              </span>
            )}
            <Button
              type="button"
              size={running ? "sm" : "icon"}
              className="rounded-full shadow-none"
              aria-label={sendLabel}
              title={sendLabel}
              disabled={!canSend}
              onClick={() => void submit()}
            >
              {sending ? <Loader2 className="animate-spin" /> : <ArrowUp strokeWidth={2.5} />}
              {running && <span className="hidden @min-[480px]/composer:inline">{sendLabel}</span>}
            </Button>
          </div>
        </div>
      </div>
      {running && (
        <p id={hint} className="mt-2 text-caption leading-4 text-muted-foreground">
          {t("chat.feedbackIsQueuedForTheNextInputBoundary")}
        </p>
      )}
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
    </div>
  );
}
