import type { ComponentProps } from "react";
import { cn } from "@/lib/utils";
import { fieldVariants } from "./field";

export function Textarea({
  className,
  variant = "field",
  ...props
}: ComponentProps<"textarea"> & { variant?: "field" | "embedded" }) {
  return (
    <textarea
      data-slot="textarea"
      className={
        variant === "embedded"
          ? cn(
              "block w-full min-w-0 resize-none bg-transparent caret-primary outline-none placeholder:text-muted-foreground focus-visible:ring-2 focus-visible:ring-inset focus-visible:ring-ring",
              className,
            )
          : cn("flex w-full resize-none", fieldVariants({ density: "multiline" }), className)
      }
      {...props}
    />
  );
}
