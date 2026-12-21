import type { ComponentType } from "react";
import { Button } from "@/components/ui/button";
import { cn } from "@/lib/utils";

export function PanelToggle({
  icon: Icon,
  label,
  focusTarget,
  accessibleLabel = label,
  description,
  className,
  open,
  count,
  onClick,
}: {
  icon: ComponentType;
  label: string;
  focusTarget?: string;
  accessibleLabel?: string;
  description?: string;
  className?: string;
  open: boolean;
  count?: number;
  onClick: () => void;
}) {
  return (
    <Button
      type="button"
      size="sm"
      variant={open ? "secondary" : "ghost"}
      data-focus={focusTarget}
      aria-label={accessibleLabel}
      title={description}
      aria-expanded={open}
      onClick={onClick}
      className={cn("gap-1 px-2 @min-[600px]/chat:gap-2", className)}
    >
      <Icon />
      <span className="hidden @min-[600px]/chat:inline">{label}</span>
      {count !== undefined && count > 0 && <span className="tabular-nums">{count}</span>}
    </Button>
  );
}
