import { ArrowDown } from "lucide-react";
import { type ReactNode, useLayoutEffect, useRef, useState } from "react";
import { Button } from "@/components/ui/button";
import { useMessages } from "@/i18n";

const OVERLAY_GAP = 12;

export function TranscriptOverlays({
  showLatest,
  onLatest,
  dock,
}: {
  showLatest: boolean;
  onLatest: () => void;
  dock?: ReactNode;
}) {
  const t = useMessages();

  const canvas = useRef<HTMLDivElement>(null);
  const panels = useRef<HTMLDivElement>(null);
  const latest = useRef<HTMLButtonElement>(null);
  const [position, setPosition] = useState<{ center?: number; bottom: number }>({
    bottom: OVERLAY_GAP,
  });

  useLayoutEffect(() => {
    const root = canvas.current;
    const button = latest.current;
    if (!showLatest || !root || !button) return;
    const children = dock ? Array.from(panels.current?.children ?? []) : [];
    const measure = () => {
      const bounds = root.getBoundingClientRect();
      const width = button.getBoundingClientRect().width;
      if (!bounds.width || !width) return;
      let center = bounds.width / 2;
      let bottom = OVERLAY_GAP;
      const occupied = children
        .map((child) => child.getBoundingClientRect())
        .filter((rect) => rect.width > 0 && rect.height > 0);
      if (occupied.length) {
        const left = Math.min(...occupied.map((rect) => rect.left)) - bounds.left;
        const beforePanels = left - OVERLAY_GAP - width / 2;
        if (beforePanels >= width / 2) center = Math.min(center, beforePanels);
        else bottom = (panels.current?.getBoundingClientRect().height ?? 0) + OVERLAY_GAP;
      }
      setPosition((previous) =>
        previous.center === center && previous.bottom === bottom ? previous : { center, bottom },
      );
    };
    measure();
    const observer = new ResizeObserver(measure);
    for (const element of [root, button, panels.current, ...children])
      if (element) observer.observe(element);
    return () => observer.disconnect();
  }, [showLatest, dock]);

  if (!showLatest && !dock) return null;
  return (
    <div className="pointer-events-none absolute inset-x-0 bottom-0 z-20 mx-auto w-full max-w-[1040px] px-5 @min-[640px]/chat:px-10">
      <div ref={canvas} className="relative w-full">
        {showLatest && (
          <Button
            ref={latest}
            variant="outline"
            size="sm"
            className="pointer-events-auto absolute -translate-x-1/2 bg-background"
            style={{ left: position.center ?? "50%", bottom: position.bottom }}
            onClick={onLatest}
          >
            <ArrowDown />
            {t("chat.latestMessages")}
          </Button>
        )}
        {dock && (
          <div
            ref={panels}
            className="absolute bottom-0 right-0 flex w-full max-w-sm flex-col items-end gap-2"
          >
            {dock}
          </div>
        )}
      </div>
    </div>
  );
}
