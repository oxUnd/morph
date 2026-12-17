import * as Dialog from "@radix-ui/react-dialog";
import { Check, Copy, Lock, Pencil, StickyNote } from "lucide-react";
import { useEffect, useRef, useState } from "react";
import { Markdown } from "@/components/markdown";
import { Button } from "@/components/ui/button";
import { Notice } from "@/components/ui/notice";
import { PanelHeader, PanelTitle } from "@/components/ui/panel-header";
import { useMessages } from "@/i18n";
import { cn } from "@/lib/utils";
import { CanvasSheet, CanvasSheetActions, useCanvasSheet } from "./canvas-sheet";
import { CanvasTextarea } from "./canvas-textarea";

export function CanvasNoteViewer({
  title,
  text,
  trigger,
  onText,
  onClose,
}: {
  title: string;
  text: string;
  trigger: HTMLButtonElement;
  onText?: (text: string) => void;
  onClose: () => void;
}) {
  const t = useMessages();
  const { sheet, large, resize } = useCanvasSheet();
  const reader = useRef<HTMLElement>(null);
  const input = useRef<HTMLTextAreaElement>(null);
  const [editing, setEditing] = useState(false);
  const [copyStatus, setCopyStatus] = useState<"copied" | "failed" | null>(null);
  const writable = !!onText;
  useEffect(() => {
    if (!writable) setEditing(false);
    (editing && writable ? input.current : reader.current)?.focus({ preventScroll: true });
  }, [editing, writable]);
  useEffect(() => {
    if (!copyStatus) return;
    const timer = window.setTimeout(() => setCopyStatus(null), 2500);
    return () => window.clearTimeout(timer);
  }, [copyStatus]);

  async function copy() {
    try {
      await navigator.clipboard.writeText(text);
      setCopyStatus("copied");
    } catch {
      setCopyStatus("failed");
    }
  }

  return (
    <Dialog.Root open onOpenChange={(open) => !open && onClose()}>
      <Dialog.Portal>
        <Dialog.Overlay data-canvas-control className="fixed inset-0 z-[70] bg-black/25" />
        <Dialog.Content
          asChild
          aria-describedby={undefined}
          onOpenAutoFocus={(event) => {
            event.preventDefault();
            reader.current?.focus({ preventScroll: true });
          }}
          onCloseAutoFocus={(event) => {
            event.preventDefault();
            trigger.focus({ preventScroll: true });
          }}
          onEscapeKeyDown={(event) => {
            if (event.isComposing) event.preventDefault();
            else if (editing) {
              event.preventDefault();
              setEditing(false);
            } else if (large) {
              event.preventDefault();
              resize(false);
            }
          }}
        >
          <CanvasSheet
            ref={sheet}
            data-expanded={large}
            className={cn(
              "fixed top-1/2 left-1/2 z-[75] -translate-x-1/2 -translate-y-1/2 overflow-hidden outline-none",
              large
                ? "h-[calc(100dvh-1.5rem)] w-[min(70rem,100vw-1.5rem)]"
                : "h-[min(85dvh,56rem)] w-[min(48rem,100vw-1.5rem)]",
            )}
          >
            <PanelHeader className="text-muted-foreground">
              <StickyNote aria-hidden className="size-4 shrink-0" />
              <Dialog.Title asChild>
                <PanelTitle className="flex-1" title={title}>
                  {title}
                </PanelTitle>
              </Dialog.Title>
              {!onText && (
                <Lock aria-label={t("canvas.readOnlyNote")} className="size-4 shrink-0" />
              )}
              <CanvasSheetActions
                large={large}
                resize={resize}
                closeLabel={t("canvas.closeNoteViewer")}
                onClose={onClose}
              >
                <Button
                  type="button"
                  variant="ghost"
                  size="icon-sm"
                  className="rounded-full"
                  disabled={!text}
                  title={t("common.copyText")}
                  aria-label={copyStatus === "copied" ? t("common.copied") : t("common.copyText")}
                  onClick={copy}
                >
                  {copyStatus === "copied" ? <Check /> : <Copy />}
                </Button>
                {onText && (
                  <Button
                    type="button"
                    variant="ghost"
                    size="icon-sm"
                    className="rounded-full"
                    aria-label={editing ? t("common.done") : t("common.editNote")}
                    title={editing ? t("common.done") : t("common.editNote")}
                    onClick={() => setEditing(!editing)}
                  >
                    {editing ? <Check /> : <Pencil />}
                  </Button>
                )}
              </CanvasSheetActions>
            </PanelHeader>
            {copyStatus === "failed" && (
              <Notice className="mx-5 mt-3">
                {t("chat.couldNotCopyCheckClipboardPermissionsAndTry")}
              </Notice>
            )}
            {editing && onText ? (
              <CanvasTextarea
                inputRef={input}
                aria-label={t("canvas.editCanvasNote")}
                variant="embedded"
                className="min-h-0 flex-1 overscroll-contain p-5 text-base leading-7 sm:px-10 sm:py-8"
                value={text}
                maxLength={20_000}
                onText={onText}
                onKeyDown={(event) => {
                  if (
                    !event.nativeEvent.isComposing &&
                    event.key === "Enter" &&
                    (event.metaKey || event.ctrlKey)
                  ) {
                    event.preventDefault();
                    setEditing(false);
                  }
                }}
              />
            ) : (
              <section
                ref={reader}
                aria-label={t("common.canvasNote")}
                // biome-ignore lint/a11y/noNoninteractiveTabindex: allow keyboard scrolling of the note body.
                tabIndex={0}
                className="min-h-0 flex-1 overflow-auto overscroll-contain p-5 select-text focus-visible:-outline-offset-1 sm:px-10 sm:py-8"
              >
                {text ? (
                  <Markdown
                    content={text}
                    interactive={false}
                    className="text-base! leading-7! [&_p]:whitespace-pre-line"
                  />
                ) : (
                  <span className="text-muted-foreground">{t("common.emptyNote")}</span>
                )}
              </section>
            )}
          </CanvasSheet>
        </Dialog.Content>
      </Dialog.Portal>
    </Dialog.Root>
  );
}
