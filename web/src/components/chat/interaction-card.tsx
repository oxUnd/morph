import type { LucideIcon } from "lucide-react";
import type { ReactNode } from "react";
import { cn } from "@/lib/utils";

export function InteractionCard({
  tone,
  icon: Icon,
  label,
  badges,
  prompt,
  children,
  status,
  actions,
}: {
  tone: "warning" | "primary";
  icon: LucideIcon;
  label: string;
  badges: ReactNode;
  prompt: ReactNode;
  children: ReactNode;
  status: ReactNode;
  actions: ReactNode;
}) {
  const warning = tone === "warning";
  return (
    <div
      className={cn(
        "relative overflow-hidden rounded-lg border bg-card p-4 sm:p-5",
        warning ? "border-warning/30" : "border-primary/25",
      )}
    >
      <div className="flex items-start gap-3">
        <span
          className={cn(
            "flex size-8 shrink-0 items-center justify-center rounded-lg",
            warning ? "bg-warning/10 text-warning" : "bg-primary/10 text-primary",
          )}
        >
          <Icon className="size-4" aria-hidden />
        </span>
        <div className="min-w-0 flex-1">
          <div className="flex flex-wrap items-center gap-2">
            <span
              className={cn(
                "text-caption font-semibold",
                warning ? "text-warning" : "text-primary",
              )}
            >
              {label}
            </span>
            {badges}
          </div>
          <div className="mt-2 text-reading leading-6">{prompt}</div>
        </div>
      </div>
      {children}
      <div className="mt-4 flex flex-wrap items-center gap-2">
        {status}
        <div className="ml-auto flex flex-wrap items-center justify-end gap-2">{actions}</div>
      </div>
    </div>
  );
}
