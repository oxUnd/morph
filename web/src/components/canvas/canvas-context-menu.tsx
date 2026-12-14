import * as Popover from "@radix-ui/react-popover";
import type { LucideIcon } from "lucide-react";
import { useRef } from "react";
import { cn } from "@/lib/utils";
import { CanvasButton as Button } from "./canvas-button";

export interface CanvasContextCommand {
  label: string;
  icon: LucideIcon;
  action: () => void;
  disabled?: boolean;
  destructive?: boolean;
  hotkey?: "copy" | "paste" | "duplicate" | "undo" | "redo" | "remove";
  preserveFocus?: boolean;
}

export function CanvasContextMenu({
  point,
  groups,
  onClose,
  onError,
  restoreFocus,
}: {
  point: { x: number; y: number };
  groups: CanvasContextCommand[][];
  onClose: () => void;
  onError: (error: unknown) => void;
  restoreFocus: () => void;
}) {
  const content = useRef<HTMLDivElement>(null);
  const focusCanvas = useRef(true);
  const anchor = useRef({ getBoundingClientRect: () => new DOMRect(point.x, point.y, 0, 0) });
  anchor.current.getBoundingClientRect = () => new DOMRect(point.x, point.y, 0, 0);
  const modifier = /mac/i.test(navigator.platform) ? "⌘" : "Ctrl+";
  function run(command: CanvasContextCommand) {
    if (command.disabled) return;
    focusCanvas.current = !command.preserveFocus;
    onClose();
    try {
      command.action();
    } catch (error) {
      onError(error);
    }
  }
  return (
    <Popover.Root
      open
      modal={false}
      onOpenChange={(open) => {
        if (!open) onClose();
      }}
    >
      <Popover.Anchor virtualRef={anchor} />
      <Popover.Portal>
        <Popover.Content
          ref={content}
          role="menu"
          aria-label="Canvas context menu"
          data-canvas-control
          side="bottom"
          align="start"
          sideOffset={0}
          collisionPadding={8}
          className="z-[70] max-h-[var(--radix-popover-content-available-height)] w-60 max-w-[calc(100vw-1rem)] overflow-y-auto overscroll-contain rounded-lg border border-border bg-popover p-1 text-popover-foreground shadow-lg outline-none"
          onOpenAutoFocus={(event) => {
            event.preventDefault();
            content.current?.querySelector<HTMLButtonElement>("button:not(:disabled)")?.focus();
          }}
          onInteractOutside={() => {
            focusCanvas.current = false;
          }}
          onCloseAutoFocus={(event) => {
            event.preventDefault();
            if (focusCanvas.current) restoreFocus();
          }}
          onContextMenu={(event) => {
            if (!event.shiftKey) event.preventDefault();
          }}
          onKeyDown={(event) => {
            event.stopPropagation();
            const buttons = [
              ...event.currentTarget.querySelectorAll<HTMLButtonElement>("button:not(:disabled)"),
            ];
            const index = buttons.indexOf(document.activeElement as HTMLButtonElement);
            if (["ArrowDown", "ArrowUp", "Home", "End"].includes(event.key)) {
              event.preventDefault();
              const next =
                event.key === "Home"
                  ? 0
                  : event.key === "End"
                    ? buttons.length - 1
                    : (index + (event.key === "ArrowUp" ? -1 : 1) + buttons.length) %
                      buttons.length;
              buttons[next]?.focus();
            } else if (event.key === "Escape") {
              event.preventDefault();
              onClose();
            } else {
              const modified = event.metaKey || event.ctrlKey;
              const hotkey =
                modified && event.key.toLowerCase() === "c"
                  ? "copy"
                  : modified && event.key.toLowerCase() === "v"
                    ? "paste"
                    : modified && event.key.toLowerCase() === "d"
                      ? "duplicate"
                      : modified && event.key.toLowerCase() === "z"
                        ? event.shiftKey
                          ? "redo"
                          : "undo"
                        : modified && event.key.toLowerCase() === "y"
                          ? "redo"
                          : event.key === "Delete" || event.key === "Backspace"
                            ? "remove"
                            : undefined;
              const command = hotkey
                ? groups.flat().find((command) => command.hotkey === hotkey)
                : undefined;
              if (command) {
                event.preventDefault();
                run(command);
              }
            }
          }}
        >
          {groups
            .filter((group) => group.length)
            .map((group, index) => (
              <div key={group[0].label}>
                {index > 0 && <hr className="my-1 border-t border-border" />}
                {group.map(({ icon: Icon, ...command }) => (
                  <Button
                    variant="ghost"
                    key={command.label}
                    type="button"
                    role="menuitem"
                    disabled={command.disabled}
                    onClick={() => run({ ...command, icon: Icon })}
                    className={cn(
                      "h-auto min-h-8 w-full gap-2 whitespace-normal rounded-md px-2 py-1.5 text-left focus:bg-accent disabled:opacity-50 [&_svg]:size-3.5",
                      command.destructive && "text-destructive",
                    )}
                  >
                    <Icon className="size-3.5 shrink-0" />
                    <span className="flex-1">{command.label}</span>
                    {command.hotkey && (
                      <span aria-hidden className="text-[10px] text-muted-foreground">
                        {command.hotkey === "copy"
                          ? `${modifier}C`
                          : command.hotkey === "paste"
                            ? `${modifier}V`
                            : command.hotkey === "duplicate"
                              ? `${modifier}D`
                              : command.hotkey === "undo"
                                ? `${modifier}Z`
                                : command.hotkey === "redo"
                                  ? `${modifier}⇧Z`
                                  : "Del"}
                      </span>
                    )}
                  </Button>
                ))}
              </div>
            ))}
        </Popover.Content>
      </Popover.Portal>
    </Popover.Root>
  );
}
