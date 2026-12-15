import { cva } from "class-variance-authority";

export const fieldVariants = cva(
  "min-w-0 rounded-md border border-input bg-input-background text-foreground outline-none transition-[color,box-shadow,border-color] placeholder:text-muted-foreground focus-visible:border-ring focus-visible:ring-2 focus-visible:ring-ring aria-invalid:border-destructive aria-invalid:focus-visible:ring-destructive disabled:cursor-not-allowed disabled:bg-muted disabled:text-muted-foreground",
  {
    variants: {
      density: {
        default: "h-9 px-3 py-1 text-sm shadow-sm",
        compact: "h-8 px-2.5 py-1 text-xs [@media(pointer:coarse)]:min-h-10",
        multiline: "min-h-16 px-3 py-2 text-sm shadow-sm",
      },
    },
    defaultVariants: { density: "default" },
  },
);

export type FieldDensity = "default" | "compact";
