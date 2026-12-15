import type { ComponentProps } from "react";
import { cn } from "@/lib/utils";

export function PanelTitle({
  as: Heading = "h2",
  className,
  ...props
}: ComponentProps<"h2"> & { as?: "h1" | "h2" }) {
  return (
    <Heading
      data-slot="panel-title"
      className={cn("min-w-0 truncate text-sm font-medium", className)}
      {...props}
    />
  );
}

export function PanelHeader({ className, ...props }: ComponentProps<"header">) {
  return (
    <header
      data-slot="panel-header"
      className={cn(
        "@container/panel flex h-panel min-w-0 shrink-0 flex-nowrap items-center gap-2 border-b border-border px-4",
        className,
      )}
      {...props}
    />
  );
}
