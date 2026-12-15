import type { LucideIcon } from "lucide-react";
import { Button, type ButtonProps } from "@/components/ui/button";
import { MenuAction } from "@/components/ui/menu-action";

export function FileAction({
  icon: Icon,
  label,
  viewer,
  menu,
  ...props
}: Omit<ButtonProps, "children" | "size" | "variant" | "asChild" | "className"> & {
  icon: LucideIcon;
  label: string;
  viewer?: boolean;
  menu?: boolean;
}) {
  if (menu)
    return (
      <MenuAction title={label} {...props}>
        <Icon />
        {label}
      </MenuAction>
    );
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
