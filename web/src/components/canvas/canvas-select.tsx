import * as Select from "@radix-ui/react-select";
import { Check, ChevronDown, ChevronUp } from "lucide-react";
import type { ComponentProps, ReactNode } from "react";
import { cn } from "@/lib/utils";

type CanvasSelectOption = { value: string; label: string; disabled?: boolean };
type CanvasSelectProps = Omit<ComponentProps<typeof Select.Trigger>, "value" | "children"> & {
  value: string | number;
  display?: ReactNode;
  options: CanvasSelectOption[];
  onValueChange: (value: string) => void;
  portalContainer?: ComponentProps<typeof Select.Portal>["container"];
};

export function CanvasSelect({
  className,
  value,
  display,
  options,
  onValueChange,
  portalContainer,
  disabled,
  ...props
}: CanvasSelectProps) {
  return (
    <span className={cn("relative block min-w-0", className)}>
      <Select.Root
        value={`option:${value}`}
        onValueChange={(next) => onValueChange(next.slice("option:".length))}
        disabled={disabled}
      >
        <Select.Trigger
          {...props}
          className="flex h-8 w-full min-w-0 items-center justify-between gap-2 rounded-md border border-input bg-background px-2.5 py-1 text-left text-[11px] text-foreground transition-colors hover:border-ring/50 focus-visible:border-ring data-[state=open]:border-ring data-[state=open]:ring-1 data-[state=open]:ring-ring/30 disabled:cursor-not-allowed disabled:opacity-50 [@media(pointer:coarse)]:min-h-10"
        >
          <span className="min-w-0 truncate">
            <Select.Value>{display}</Select.Value>
          </span>
          <Select.Icon asChild>
            <ChevronDown aria-hidden="true" className="size-3.5 shrink-0 text-muted-foreground" />
          </Select.Icon>
        </Select.Trigger>
        <Select.Portal container={portalContainer}>
          <Select.Content
            data-canvas-control
            data-compact={!!display}
            position="popper"
            side="bottom"
            align="start"
            sideOffset={4}
            collisionPadding={8}
            className="z-[90] max-h-[min(16rem,var(--radix-select-content-available-height))] w-[var(--radix-select-trigger-width)] data-[compact=true]:min-w-[min(15rem,var(--radix-select-content-available-width))] overflow-hidden rounded-lg border border-border bg-popover text-[11px] text-popover-foreground shadow-lg outline-none"
          >
            <Select.ScrollUpButton className="flex h-5 items-center justify-center bg-popover">
              <ChevronUp aria-hidden="true" className="size-3" />
            </Select.ScrollUpButton>
            <Select.Viewport className="p-1">
              {options.map((option) => (
                <Select.Item
                  key={option.value}
                  value={`option:${option.value}`}
                  disabled={option.disabled}
                  className="relative flex min-h-7 cursor-default items-center rounded-sm py-1 pr-6 pl-2 outline-none data-[disabled]:pointer-events-none data-[disabled]:opacity-50 data-[highlighted]:bg-accent data-[highlighted]:text-accent-foreground [@media(pointer:coarse)]:min-h-10"
                >
                  <Select.ItemText>
                    <span className="[overflow-wrap:anywhere]">{option.label}</span>
                  </Select.ItemText>
                  <Select.ItemIndicator className="absolute right-1.5 flex items-center">
                    <Check aria-hidden="true" className="size-3" />
                  </Select.ItemIndicator>
                </Select.Item>
              ))}
            </Select.Viewport>
            <Select.ScrollDownButton className="flex h-5 items-center justify-center bg-popover">
              <ChevronDown aria-hidden="true" className="size-3" />
            </Select.ScrollDownButton>
          </Select.Content>
        </Select.Portal>
      </Select.Root>
    </span>
  );
}
