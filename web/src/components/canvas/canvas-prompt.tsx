import {
  AudioLines,
  CircleAlert,
  CirclePause,
  Clapperboard,
  Image as ImageIcon,
  TextAlignStart,
} from "lucide-react";
import { useEffect, useState } from "react";
import { msg, useMessages } from "@/i18n";
import type { CanvasGeneration } from "@/lib/canvas-creative";
import { cn } from "@/lib/utils";

type Output = CanvasGeneration["modality"];

export const outputIcons = {
  image: ImageIcon,
  video: Clapperboard,
  text: TextAlignStart,
  audio: AudioLines,
};

export const promptHints = {
  get image() {
    return msg("canvas.describeTheSubjectSettingAndVisualStyle");
  },
  get video() {
    return msg("canvas.describeTheSceneMovementAndCameraDirection");
  },
  get text() {
    return msg("canvas.whatShouldTheTextSayAndWhoIs");
  },
  get audio() {
    return msg("canvas.describeTheSoundMoodAndTiming");
  },
};

export function GenerationElapsed() {
  const t = useMessages();

  const [start] = useState(() => performance.now());
  const [seconds, setSeconds] = useState(0);
  useEffect(() => {
    const timer = window.setInterval(() => {
      setSeconds(Math.floor((performance.now() - start) / 1000));
    }, 1000);
    return () => window.clearInterval(timer);
  }, [start]);
  const pad = (value: number) => String(value).padStart(2, "0");
  return (
    <span
      aria-hidden="true"
      className="shrink-0 tabular-nums"
      title={t("canvas.elapsedTimeInThisViewIncludingQueueTime")}
    >
      {pad(Math.floor(seconds / 60))}:{pad(seconds % 60)}
    </span>
  );
}

export function GenerationGlow() {
  return (
    <span
      aria-hidden="true"
      className="canvas-generation-glow pointer-events-none absolute inset-0 overflow-hidden rounded-[inherit]"
    />
  );
}

export function BlockedPreview({
  status,
  reason,
  upstream,
}: {
  status: string;
  reason: string;
  upstream: boolean;
}) {
  const Icon = upstream ? CirclePause : CircleAlert;
  return (
    <div
      role={upstream ? "status" : "alert"}
      className="mx-2 mb-2 flex min-h-24 flex-1 overflow-y-auto overscroll-contain rounded-lg bg-muted/70 px-4 py-3 text-center"
    >
      <div className="m-auto flex max-w-64 flex-col items-center gap-1.5">
        <span
          className={cn(
            "mb-1 rounded-full p-2",
            upstream
              ? "bg-muted-foreground/10 text-muted-foreground"
              : "bg-destructive/10 text-destructive",
          )}
        >
          <Icon aria-hidden className="size-5" />
        </span>
        <span className="text-detail font-medium">{status}</span>
        <p className="text-balance text-xs leading-[1.5] text-muted-foreground [overflow-wrap:anywhere]">
          {reason}
        </p>
      </div>
    </div>
  );
}

export function OutputPreview({ modality, busy }: { modality: Output; busy: boolean }) {
  const t = useMessages();

  const Icon = outputIcons[modality];
  return (
    <div className="relative mx-2 flex min-h-16 flex-1 flex-col items-center justify-center gap-2 rounded-lg bg-primary/[0.055] text-primary">
      {busy && <GenerationGlow />}
      <div className="relative flex h-12 w-24 items-center justify-center" aria-hidden="true">
        <svg viewBox="0 0 96 48" fill="none" stroke="currentColor" className="absolute inset-0">
          <title>{t("canvas.outputPreview")}</title>
          <path
            d="M1 12V5Q1 1 5 1H12M84 1H91Q95 1 95 5V12M95 36V43Q95 47 91 47H84M12 47H5Q1 47 1 43V36"
            strokeWidth="1.5"
            opacity=".42"
          />
        </svg>
        <Icon className="size-7" strokeWidth={1.5} />
        {busy && <span className="canvas-generation-scan" />}
      </div>
    </div>
  );
}
