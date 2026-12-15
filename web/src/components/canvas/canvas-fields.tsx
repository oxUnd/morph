import { ChevronRight } from "lucide-react";
import type { ComponentProps } from "react";
import { cn } from "@/lib/utils";

export function CanvasSummary({ children, className, ...props }: ComponentProps<"summary">) {
  return (
    <summary
      {...props}
      className={cn(
        "flex cursor-pointer list-none items-center gap-1.5 rounded-sm py-1 text-xs font-medium text-muted-foreground hover:text-foreground [&::-webkit-details-marker]:hidden [details[open]>&>svg:first-child]:rotate-90",
        className,
      )}
    >
      <ChevronRight aria-hidden className="size-3.5 shrink-0 transition-transform" />
      {children}
    </summary>
  );
}
