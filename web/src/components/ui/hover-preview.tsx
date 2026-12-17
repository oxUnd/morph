import * as Popover from "@radix-ui/react-popover";
import { type ReactNode, useEffect, useRef, useState } from "react";
import { cn } from "@/lib/utils";
import { Dialog } from "./dialog";
import { PopoverContent } from "./popover";

export type PreviewDisplay = { expanded: boolean; enlarge: (value: boolean) => void };

export interface HoverPreviewProps {
  children: ReactNode;
  className?: string;
  draft?: boolean;
  option?: boolean;
}

function previewPlacement(target: HTMLElement, draft: boolean, option: boolean) {
  const bounds = target.getBoundingClientRect();
  const editor = draft && target.closest('[role="textbox"]');
  // Leave the option name clickable whenever the card fits above the row.
  const space = 330;
  const side =
    option && bounds.left >= space
      ? "left"
      : option && bounds.top < 420 && window.innerWidth - bounds.right >= space
        ? "right"
        : "top";
  return {
    side,
    canvasControl: !!target.closest("[data-canvas-control]"),
    anchor: editor
      ? {
          contextElement: target,
          getBoundingClientRect() {
            // Point at this tag, but clear every line of the editable.
            const tag = target.getBoundingClientRect();
            const input = editor.getBoundingClientRect();
            return new DOMRect(tag.left, input.top - 10, tag.width, input.height + 20);
          },
        }
      : target,
  } as const;
}

export function HoverPreview({
  label,
  children,
  className,
  draft = false,
  option = false,
  preview,
}: HoverPreviewProps & {
  label: string;
  preview: (display: PreviewDisplay) => ReactNode;
}) {
  const [placement, setPlacement] = useState<ReturnType<typeof previewPlacement>>();
  const open = !!placement;
  const anchor = useRef<HTMLSpanElement>(null);
  const card = useRef<HTMLDialogElement>(null);
  const timer = useRef<ReturnType<typeof setTimeout>>(undefined);
  const touch = useRef(false);
  const [expanded, setExpanded] = useState(false);
  useEffect(() => () => clearTimeout(timer.current), []);
  function close() {
    clearTimeout(timer.current);
    setExpanded(false);
    setPlacement(undefined);
  }
  function show() {
    if (anchor.current) setPlacement(previewPlacement(anchor.current, draft, option));
  }
  function leave() {
    clearTimeout(timer.current);
    if (open && !expanded && !touch.current) timer.current = setTimeout(close, 240);
  }
  function enlarge(next: boolean) {
    const dialog = card.current;
    if (!dialog) return;
    clearTimeout(timer.current);
    // Promote the same player to the top layer without resetting playback.
    dialog.close();
    if (next) dialog.showModal();
    else dialog.show();
    setExpanded(next);
  }
  return (
    <>
      <span
        ref={anchor}
        data-hover-preview-trigger=""
        data-preview-open={open || undefined}
        className={cn(
          "inline-flex shrink-0 rounded-lg",
          draft && "cursor-pointer",
          open && !draft && "ring-2 ring-primary/75 ring-offset-1 ring-offset-background",
          className,
        )}
        onPointerEnter={(event) => {
          touch.current = event.pointerType === "touch";
          clearTimeout(timer.current);
          if (!touch.current) timer.current = setTimeout(show, 160);
        }}
        onPointerLeave={leave}
        onDragStartCapture={close}
        onPointerDown={(event) => {
          touch.current = event.pointerType === "touch";
        }}
        onClickCapture={(event) => {
          clearTimeout(timer.current);
          if (draft || (touch.current && !open)) {
            event.preventDefault();
            event.stopPropagation();
            if (open) close();
            else show();
          } else close();
        }}
      >
        {children}
      </span>
      {placement && (
        <Popover.Root open onOpenChange={(value) => !value && close()}>
          <Popover.Anchor virtualRef={{ current: placement.anchor }} />
          <PopoverContent
            role="presentation"
            data-hover-preview=""
            data-canvas-control={placement.canvasControl || undefined}
            side={placement.side}
            sideOffset={5}
            collisionPadding={10}
            hideWhenDetached={!expanded}
            className="z-[70] max-h-none max-w-none overflow-visible rounded-[14px] border-0 shadow-[0_5px_25px_#142c2526,0_1px_4px_#142c251a] outline-none"
            onOpenAutoFocus={(event) => event.preventDefault()}
            onCloseAutoFocus={(event) => event.preventDefault()}
            onFocusOutside={(event) => {
              // Closing the modal restores focus to the prompt before the inline card reopens.
              if (expanded) event.preventDefault();
            }}
            onInteractOutside={(event) => {
              if (event.target instanceof Node && anchor.current?.contains(event.target))
                event.preventDefault();
            }}
            onEscapeKeyDown={(event) => {
              event.preventDefault();
              event.stopPropagation();
              if (expanded) enlarge(false);
              else close();
            }}
            onPointerEnter={() => clearTimeout(timer.current)}
            onPointerLeave={leave}
            onMouseDown={(event) => event.stopPropagation()}
            onClick={(event) => {
              event.stopPropagation();
              if (expanded && event.target === card.current) enlarge(false);
            }}
            onKeyDown={(event) => event.stopPropagation()}
          >
            <Dialog
              ref={card}
              open
              aria-label={label}
              onCancel={(event) => {
                event.preventDefault();
                enlarge(false);
              }}
              className={cn(
                "border-0 p-1.5 shadow-none outline-none",
                expanded
                  ? "fixed inset-0 m-auto w-fit max-w-[96vw] rounded-xl backdrop:bg-black/75"
                  : "static m-0 max-h-[min(80dvh,var(--radix-popover-content-available-height))] max-w-[calc(100vw-20px)] overflow-auto rounded-[14px]",
              )}
            >
              {preview({ expanded, enlarge })}
            </Dialog>
            <Popover.Arrow width={16} height={8} className="fill-popover" />
          </PopoverContent>
        </Popover.Root>
      )}
    </>
  );
}
