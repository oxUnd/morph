import { Slot } from "@radix-ui/react-slot";
import { cva, type VariantProps } from "class-variance-authority";
import type { ComponentProps } from "react";
import { cn } from "@/lib/utils";

const buttonVariants = cva(
  "inline-flex shrink-0 select-none items-center justify-center gap-2 whitespace-nowrap rounded-md text-sm font-medium outline-none transition-[color,background-color,border-color,box-shadow,opacity] focus-visible:ring-2 focus-visible:ring-ring focus-visible:ring-offset-2 focus-visible:ring-offset-background disabled:pointer-events-none disabled:bg-secondary disabled:text-muted-foreground disabled:shadow-none [&_svg]:pointer-events-none [&_svg]:shrink-0",
  {
    variants: {
      variant: {
        default: "bg-primary text-primary-foreground shadow-sm hover:bg-primary-hover",
        secondary: "bg-secondary text-secondary-foreground hover:bg-secondary/80",
        outline:
          "border border-input bg-input-background hover:bg-accent hover:text-accent-foreground",
        ghost: "hover:bg-accent hover:text-accent-foreground",
        destructive: "bg-destructive text-destructive-foreground shadow-sm hover:bg-destructive/90",
        subtle: "bg-muted text-foreground hover:bg-muted/80",
        link: "text-primary underline-offset-4 hover:underline",
      },
      size: {
        toolbar:
          "h-6 gap-1 px-1.5 text-caption [&_svg]:size-3 @min-[800px]/panel:h-8 @min-[800px]/panel:gap-1.5 @min-[800px]/panel:px-2 @min-[800px]/panel:text-xs @min-[800px]/panel:[&_svg]:size-3.5",
        "toolbar-icon":
          "size-6 p-0 [&_svg]:size-3 @min-[800px]/panel:size-8 @min-[800px]/panel:[&_svg]:size-3.5",
        inline:
          "h-auto max-w-full whitespace-normal p-0 text-left text-[length:inherit] [&_svg]:size-3",
        xs: "h-6 gap-1 px-1.5 text-caption [&_svg]:size-3",
        "icon-xs": "size-6 p-0 [&_svg]:size-3",
        compact: "h-7 gap-1.5 px-2 text-xs [&_svg]:size-3.5",
        "icon-compact": "size-7 p-0 [&_svg]:size-3.5",
        hero: "h-14 rounded-lg px-7 text-lg [&_svg]:size-5",
        tile: "h-12 flex-col gap-1 px-1.5 text-caption [&_svg]:size-4",
        "icon-lg": "size-10 [&_svg]:size-4",
        default: "h-9 px-4 py-2 [&_svg]:size-4",
        sm: "h-8 rounded-md px-3 text-xs [&_svg]:size-3.5",
        lg: "h-10 rounded-md px-6 [&_svg]:size-4",
        icon: "size-9 [&_svg]:size-4",
        "icon-sm": "size-8 rounded-md [&_svg]:size-3.5",
      },
    },
    compoundVariants: [
      {
        size: [
          "toolbar",
          "toolbar-icon",
          "xs",
          "icon-xs",
          "compact",
          "icon-compact",
          "sm",
          "icon-sm",
        ],
        className: "[@media(pointer:coarse)]:min-h-9 [@media(pointer:coarse)]:min-w-9",
      },
    ],
    defaultVariants: { variant: "default", size: "default" },
  },
);

export interface ButtonProps extends ComponentProps<"button">, VariantProps<typeof buttonVariants> {
  asChild?: boolean;
}

export function Button({ className, variant, size, asChild = false, ...props }: ButtonProps) {
  const Comp = asChild ? Slot : "button";
  return (
    <Comp
      data-slot="button"
      data-size={size ?? "default"}
      className={cn(buttonVariants({ variant, size }), className)}
      {...props}
    />
  );
}

export { buttonVariants };
