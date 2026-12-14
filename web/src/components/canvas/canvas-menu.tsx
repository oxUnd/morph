import * as Popover from "@radix-ui/react-popover";
import type { LucideIcon } from "lucide-react";
import type { ReactNode } from "react";
import { CanvasButton as Button } from "./canvas-button";

export function CanvasMenu({
  label,
  trigger,
  anchor,
  children,
  align = "start",
  open,
  onOpenChange,
  onCloseAutoFocus,
}: {
  label: string;
  trigger: ReactNode;
  anchor?: { x: number; y: number };
  children: ReactNode;
  align?: "start" | "end";
  open?: boolean;
  onOpenChange?: (open: boolean) => void;
  onCloseAutoFocus?: (event: Event) => void;
}) {
  return (
    <Popover.Root open={open} onOpenChange={onOpenChange}>
      {anchor ? (
        <Popover.Anchor
          virtualRef={{
            current: { getBoundingClientRect: () => new DOMRect(anchor.x, anchor.y, 0, 0) },
          }}
        />
      ) : (
        <Popover.Trigger asChild>{trigger}</Popover.Trigger>
      )}
      <Popover.Portal>
        <Popover.Content
          data-canvas-control
          onKeyDown={(event) => event.stopPropagation()}
          aria-label={label}
          onCloseAutoFocus={onCloseAutoFocus}
          align={align}
          sideOffset={8}
          collisionPadding={12}
          className="z-50 max-h-[min(36rem,var(--radix-popover-content-available-height))] w-[min(20rem,calc(100vw-1.5rem))] overflow-y-auto overscroll-contain rounded border border-border bg-popover p-1 text-popover-foreground shadow-lg outline-none"
        >
          {children}
        </Popover.Content>
      </Popover.Portal>
    </Popover.Root>
  );
}

export function CanvasMenuAction({
  icon: Icon,
  children,
  description,
  onClick,
  disabled,
  label,
}: {
  icon: LucideIcon;
  children: ReactNode;
  description?: string;
  onClick: () => void;
  disabled?: boolean;
  label?: string;
}) {
  return (
    <Popover.Close asChild>
      <Button
        variant="ghost"
        disabled={disabled}
        aria-label={label}
        onClick={onClick}
        className="h-auto min-h-8 w-full justify-start gap-2 whitespace-normal px-2 py-1.5 text-left text-[11px]"
      >
        <Icon className="size-3.5 text-muted-foreground" />
        <span className="min-w-0">
          <span className="block font-medium">{children}</span>
          {description && (
            <span className="mt-0.5 block text-[11px] font-normal leading-4 text-muted-foreground">
              {description}
            </span>
          )}
        </span>
      </Button>
    </Popover.Close>
  );
}

export function CanvasMenuHeading({ children }: { children: ReactNode }) {
  return (
    <p className="px-3 pb-1 pt-2 text-[10px] font-medium uppercase tracking-wider text-muted-foreground">
      {children}
    </p>
  );
}
