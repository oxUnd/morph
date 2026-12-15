import type { ComponentProps } from "react";
import { cn } from "@/lib/utils";

export function Dialog({ className, ...props }: ComponentProps<"dialog">) {
  return (
    <dialog
      data-slot="dialog"
      className={cn(
        "m-auto max-h-[90dvh] overflow-y-auto rounded-xl border border-border bg-popover p-5 text-popover-foreground shadow-xl backdrop:bg-black/50",
        className,
      )}
      {...props}
    />
  );
}
