import type { ComponentProps } from "react";
import { cn } from "@/lib/utils";

export function Notice({
  tone = "error",
  className,
  ...props
}: ComponentProps<"div"> & { tone?: "error" | "warning" }) {
  return (
    <div
      role={tone === "error" ? "alert" : "status"}
      className={cn(
        "rounded-md border px-3 py-2 text-xs leading-5 [overflow-wrap:anywhere]",
        tone === "error"
          ? "border-destructive/25 bg-destructive/5 text-destructive"
          : "border-warning/25 bg-warning/5 text-warning",
        className,
      )}
      {...props}
    />
  );
}
