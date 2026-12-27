import * as Primitive from "@radix-ui/react-select";
import { Check, ChevronDown, ChevronUp } from "lucide-react";
import type { ComponentProps, ReactNode } from "react";
import { type FieldDensity, fieldVariants } from "@/components/ui/field";
import { cn } from "@/lib/utils";

type SelectOption = { value: string; label: string; disabled?: boolean; lang?: string };
export type SelectProps = Omit<ComponentProps<typeof Primitive.Trigger>, "value" | "children"> & {
  value: string | number;
  density?: FieldDensity;
  canvasControl?: boolean;
  display?: ReactNode;
  options: SelectOption[];
  onValueChange: (value: string) => void;
  portalContainer?: ComponentProps<typeof Primitive.Portal>["container"];
};

export function Select({
  density = "default",
  canvasControl,
  className,
  value,
  display,
  options,
  onValueChange,
  portalContainer,
  disabled,
  ...props
}: SelectProps) {
  return (
    <span className={cn("relative block min-w-0", className)}>
      <Primitive.Root
        value={`option:${value}`}
        onValueChange={(next) => onValueChange(next.slice("option:".length))}
        disabled={disabled}
      >
        <Primitive.Trigger
          {...props}
          className={cn(
            fieldVariants({ density }),
            "flex w-full items-center justify-between gap-2 text-left hover:border-ring/50 data-[state=open]:border-ring data-[state=open]:ring-1 data-[state=open]:ring-ring/30",
          )}
        >
          <span className="min-w-0 truncate">
            <Primitive.Value>{display}</Primitive.Value>
          </span>
          <Primitive.Icon asChild>
            <ChevronDown aria-hidden="true" className="size-3.5 shrink-0 text-muted-foreground" />
          </Primitive.Icon>
        </Primitive.Trigger>
        <Primitive.Portal container={portalContainer}>
          <Primitive.Content
            data-canvas-control={canvasControl}
            data-compact={!!display}
            position="popper"
            side="bottom"
            align="start"
            sideOffset={4}
            collisionPadding={8}
            className={cn(
              density === "compact" ? "text-xs" : "text-sm",
              "z-[90] max-h-[min(16rem,var(--radix-select-content-available-height))] w-[var(--radix-select-trigger-width)] data-[compact=true]:min-w-[min(15rem,var(--radix-select-content-available-width))] overflow-hidden rounded-lg border border-border bg-popover text-popover-foreground shadow-lg outline-none",
            )}
          >
            <Primitive.ScrollUpButton className="flex h-5 items-center justify-center bg-popover">
              <ChevronUp aria-hidden="true" className="size-3" />
            </Primitive.ScrollUpButton>
            <Primitive.Viewport className="p-1">
              {options.map((option) => (
                <Primitive.Item
                  key={option.value}
                  value={`option:${option.value}`}
                  disabled={option.disabled}
                  lang={option.lang}
                  className={cn(
                    density === "compact" ? "min-h-7" : "min-h-9",
                    "relative flex cursor-default items-center rounded-sm py-1 pr-6 pl-2 outline-none data-[disabled]:pointer-events-none data-[disabled]:opacity-50 data-[highlighted]:bg-accent data-[highlighted]:text-accent-foreground [@media(pointer:coarse)]:min-h-10",
                  )}
                >
                  <Primitive.ItemText>
                    <span className="[overflow-wrap:anywhere]">{option.label}</span>
                  </Primitive.ItemText>
                  <Primitive.ItemIndicator className="absolute right-1.5 flex items-center">
                    <Check aria-hidden="true" className="size-3" />
                  </Primitive.ItemIndicator>
                </Primitive.Item>
              ))}
            </Primitive.Viewport>
            <Primitive.ScrollDownButton className="flex h-5 items-center justify-center bg-popover">
              <ChevronDown aria-hidden="true" className="size-3" />
            </Primitive.ScrollDownButton>
          </Primitive.Content>
        </Primitive.Portal>
      </Primitive.Root>
    </span>
  );
}
