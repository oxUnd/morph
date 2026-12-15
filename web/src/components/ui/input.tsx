import { Check } from "lucide-react";
import type { ComponentProps } from "react";
import { cn } from "@/lib/utils";
import { type FieldDensity, fieldVariants } from "./field";

export function Input({
  className,
  type,
  density,
  ...props
}: ComponentProps<"input"> & { density?: FieldDensity | "inline" }) {
  if (type === "file") return <input {...props} type="file" className={className} />;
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
  if (density === "inline")
    return (
      <input
        {...props}
        type={type}
        className={cn(
          "min-w-0 bg-transparent focus-visible:ring-2 focus-visible:ring-ring outline-none",
          className,
        )}
      />
    );
  return (
    <input
      type={type}
      data-slot="input"
      className={cn("flex w-full", fieldVariants({ density }), className)}
      {...props}
    />
  );
}
