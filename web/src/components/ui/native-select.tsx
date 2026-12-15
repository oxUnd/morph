import type { ComponentProps } from "react";
import { cn } from "@/lib/utils";
import { type FieldDensity, fieldVariants } from "./field";

export function NativeSelect({
  density,
  className,
  ...props
}: ComponentProps<"select"> & { density?: FieldDensity }) {
  return (
    <select data-slot="select" className={cn(fieldVariants({ density }), className)} {...props} />
  );
}
