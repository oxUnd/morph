import { Check, ChevronRight } from "lucide-react";
import type { ComponentProps } from "react";
import { Input } from "@/components/ui/input";
import { cn } from "@/lib/utils";

export function CanvasInput({ type, className, ...props }: ComponentProps<"input">) {
  if (type === "checkbox")
    return (
      <span className="relative inline-flex shrink-0 items-center justify-center">
        <input
          {...props}
          type={type}
          className={cn(
            "peer size-4 cursor-pointer appearance-none rounded border border-input bg-background checked:border-primary checked:bg-primary disabled:cursor-not-allowed disabled:opacity-50 forced-colors:appearance-auto",
            className,
          )}
        />
        <Check
          aria-hidden
          className="pointer-events-none absolute hidden size-3 text-primary-foreground peer-checked:block forced-colors:invisible"
          strokeWidth={3}
        />
      </span>
    );
  if (type === "range")
    return (
      <input
        {...props}
        type={type}
        className={cn("h-5 cursor-pointer accent-primary disabled:cursor-not-allowed", className)}
      />
    );
  return (
    <Input
      {...props}
      type={type}
      className={cn(
        "h-8 bg-background px-2.5 text-xs text-foreground shadow-none [@media(pointer:coarse)]:min-h-10",
        className,
      )}
    />
  );
}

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
