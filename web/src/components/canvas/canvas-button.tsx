import { Button, type ButtonProps } from "@/components/ui/button";
import { cn } from "@/lib/utils";

export function CanvasButton({ size = "sm", className, ...props }: ButtonProps) {
  const icon = size === "icon" || size === "icon-sm";
  return (
    <Button
      {...props}
      size={size}
      className={cn(
        "h-6 gap-1 rounded-sm px-1.5 text-[11px] [&_svg]:size-3 [@media(pointer:coarse)]:min-h-9 [@media(pointer:coarse)]:min-w-9",
        icon && "size-6 p-0",
        props.variant === "link" &&
          "h-auto max-w-full whitespace-normal p-0 text-left text-[length:inherit]",
        className,
      )}
    />
  );
}
