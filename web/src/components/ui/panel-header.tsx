import type { ComponentProps } from "react";
import { cn } from "@/lib/utils";

export function PanelHeader({ className, ...props }: ComponentProps<"header">) {
  return (
    <header
      data-slot="panel-header"
      className={cn(
        "flex h-[60px] min-w-0 shrink-0 flex-nowrap items-center gap-2 border-b border-border px-4",
        className,
      )}
      {...props}
    />
  );
}
