import * as Popover from "@radix-ui/react-popover";
import type { ComponentProps } from "react";
import { cn } from "@/lib/utils";

export function PopoverContent({ className, ...props }: ComponentProps<typeof Popover.Content>) {
  return (
    <Popover.Portal>
      <Popover.Content
        data-slot="popover"
        sideOffset={8}
        collisionPadding={12}
        className={cn(
          "z-50 max-h-[var(--radix-popover-content-available-height)] max-w-[var(--radix-popover-content-available-width)] overflow-auto overscroll-contain rounded-lg border border-border bg-popover text-popover-foreground shadow-lg outline-none",
          className,
        )}
        {...props}
      />
    </Popover.Portal>
  );
}
