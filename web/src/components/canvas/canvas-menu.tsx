import * as Popover from "@radix-ui/react-popover";
import type { LucideIcon } from "lucide-react";
import type { ReactNode } from "react";
import { MenuAction } from "@/components/ui/menu-action";
import { PopoverContent } from "@/components/ui/popover";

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
      <PopoverContent
        data-canvas-control
        onKeyDown={(event) => event.stopPropagation()}
        aria-label={label}
        onCloseAutoFocus={onCloseAutoFocus}
        align={align}
        className="w-[min(20rem,calc(100vw-1.5rem))] p-1"
      >
        {children}
      </PopoverContent>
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
      <MenuAction disabled={disabled} aria-label={label} onClick={onClick}>
        <Icon className="size-3.5 text-muted-foreground" />
        <span className="min-w-0">
          <span className="block font-medium">{children}</span>
          {description && (
            <span className="mt-0.5 block text-caption font-normal leading-4 text-muted-foreground">
              {description}
            </span>
          )}
        </span>
      </MenuAction>
    </Popover.Close>
  );
}

export function CanvasMenuHeading({ children }: { children: ReactNode }) {
  return (
    <p className="px-3 pb-1 pt-2 text-caption font-medium uppercase tracking-wider text-muted-foreground">
      {children}
    </p>
  );
}
