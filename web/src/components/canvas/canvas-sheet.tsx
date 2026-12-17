import { Maximize2, Minimize2 } from "lucide-react";
import { type ComponentProps, type ReactNode, useLayoutEffect, useRef, useState } from "react";
import { Button } from "@/components/ui/button";
import { CloseButton } from "@/components/ui/close-button";
import { useMessages } from "@/i18n";
import { cn } from "@/lib/utils";

function geometry(element: HTMLElement) {
  const { left, top, width, height } = getComputedStyle(element);
  return { left, top, width, height };
}

// Animate only an explicit size change. Panning and zooming should track the
// card immediately, even when its sheet is open.
export function useCanvasSheet() {
  const sheet = useRef<HTMLElement>(null);
  const [large, setLarge] = useState(false);
  const beforeResize = useRef<ReturnType<typeof geometry> | null>(null);
  const animation = useRef<Animation | undefined>(undefined);
  function resize(expand: boolean) {
    const element = sheet.current;
    if (element?.animate && !matchMedia("(prefers-reduced-motion: reduce)").matches)
      beforeResize.current = geometry(element);
    animation.current?.cancel();
    setLarge(expand);
  }
  useLayoutEffect(() => {
    const from = beforeResize.current;
    beforeResize.current = null;
    if (from && sheet.current)
      animation.current = sheet.current.animate([from, geometry(sheet.current)], {
        duration: 280,
        easing: "cubic-bezier(0.2, 0.85, 0.25, 1)",
      });
  });
  return { sheet, large, resize };
}

export function CanvasSheet({ className, ...props }: ComponentProps<"section">) {
  return (
    <section
      role="dialog"
      tabIndex={-1}
      data-canvas-control
      className={cn(
        "canvas-sheet @container/sheet flex min-w-0 flex-col overscroll-contain rounded-[22px] border border-border/80 bg-card text-card-foreground shadow-[0_5px_12px_rgb(0_0_0/0.05),0_18px_52px_rgb(0_0_0/0.14)] dark:bg-[#292929] dark:border-white/10 dark:shadow-[0_14px_48px_rgb(0_0_0/0.32)]",
        className,
      )}
      {...props}
    />
  );
}

export function CanvasSheetActions({
  large,
  resize,
  closeLabel,
  onClose,
  children,
}: {
  large: boolean;
  resize: (expand: boolean) => void;
  closeLabel: string;
  onClose: () => void;
  children?: ReactNode;
}) {
  const t = useMessages();
  const label = large ? t("common.collapse") : t("common.expand");
  return (
    <div className="flex shrink-0 items-center gap-0.5 text-muted-foreground">
      {children}
      <Button
        type="button"
        variant="ghost"
        size="icon-sm"
        className="rounded-full"
        aria-label={label}
        title={label}
        aria-expanded={large}
        onClick={() => resize(!large)}
      >
        {large ? <Minimize2 /> : <Maximize2 />}
      </Button>
      <CloseButton aria-label={closeLabel} className="rounded-full" onClick={onClose} />
    </div>
  );
}
