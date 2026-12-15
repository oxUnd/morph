import { cn } from "@/lib/utils";
import { Button, type ButtonProps } from "./button";

export function MenuAction({ className, ...props }: Omit<ButtonProps, "size" | "variant">) {
  return (
    <Button
      type="button"
      size="sm"
      variant="ghost"
      className={cn(
        "h-auto min-h-8 w-full justify-start gap-2 whitespace-normal px-2 py-1.5 text-left focus:bg-accent disabled:opacity-50",
        className,
      )}
      {...props}
    />
  );
}
