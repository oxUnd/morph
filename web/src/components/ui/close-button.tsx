import { X } from "lucide-react";
import { Button, type ButtonProps } from "./button";

type CloseButtonProps = Omit<ButtonProps, "asChild" | "children" | "type" | "variant" | "size"> & {
  "aria-label": string;
  size?: "icon" | "icon-sm" | "icon-xs" | "toolbar-icon";
};

export function CloseButton({ size = "icon-sm", ...props }: CloseButtonProps) {
  return (
    <Button type="button" variant="ghost" size={size} title={props["aria-label"]} {...props}>
      <X aria-hidden />
    </Button>
  );
}
