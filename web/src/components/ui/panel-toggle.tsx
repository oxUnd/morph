import type { LucideIcon } from "lucide-react";
import { Button } from "@/components/ui/button";

export function PanelToggle({
  icon: Icon,
  label,
  focusTarget,
  accessibleLabel = label,
  open,
  count,
  onClick,
}: {
  icon: LucideIcon;
  label: string;
  focusTarget?: string;
  accessibleLabel?: string;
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
      aria-expanded={open}
      onClick={onClick}
      className="gap-1 px-2 @min-[600px]/chat:gap-2"
    >
      <Icon />
      <span className="hidden @min-[600px]/chat:inline">{label}</span>
      {count !== undefined && count > 0 && <span className="tabular-nums">{count}</span>}
    </Button>
  );
}
