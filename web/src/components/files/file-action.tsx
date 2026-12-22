import type { LucideIcon } from "lucide-react";
import { Button, type ButtonProps } from "@/components/ui/button";

export function FileAction({
  icon: Icon,
  label,
  viewer,
  ...props
}: Omit<ButtonProps, "children" | "size" | "variant" | "asChild" | "className"> & {
  icon: LucideIcon;
  label: string;
  viewer?: boolean;
}) {
  return (
    <Button
      type="button"
      size="sm"
      variant="ghost"
      title={label}
      {...props}
      className={
        viewer
          ? "size-8 p-0 @min-[720px]/file:w-auto @min-[720px]/file:px-2"
          : "size-8 p-0 @min-[440px]/file:w-auto @min-[440px]/file:px-2"
      }
    >
      <Icon />
      <span
        className={viewer ? "hidden @min-[720px]/file:inline" : "hidden @min-[440px]/file:inline"}
      >
        {label}
      </span>
    </Button>
  );
}
