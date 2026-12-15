import { type KeyboardEvent, type PointerEvent, useRef } from "react";
import { useMessages } from "@/i18n";
import { moveVideoRange, type VideoRange } from "@/lib/media-selection";

export function VideoClipRange({
  duration,
  value,
  disabled,
  onChange,
  onPreview,
}: {
  duration: number;
  value: VideoRange;
  disabled: boolean;
  onChange: (value: VideoRange) => void;
  onPreview: () => void;
}) {
  const t = useMessages();

  const track = useRef<HTMLFieldSetElement>(null);
  const drag = useRef<{
    mode: "start" | "end" | "move";
    position: number;
    value: VideoRange;
  } | null>(null);
  function position(clientX: number) {
    const bounds = track.current?.getBoundingClientRect();
    return bounds?.width ? ((clientX - bounds.left) / bounds.width) * duration : 0;
  }
  function begin(event: PointerEvent<HTMLButtonElement>, mode: "start" | "end" | "move") {
    event.currentTarget.setPointerCapture(event.pointerId);
    drag.current = { mode, position: position(event.clientX), value };
  }
  function move(event: PointerEvent<HTMLButtonElement>) {
    const current = drag.current;
    if (current)
      onChange(
        moveVideoRange(
          current.value,
          duration,
          current.mode,
          position(event.clientX) - current.position,
        ),
      );
  }
  function key(event: KeyboardEvent<HTMLButtonElement>, mode: "start" | "end" | "move") {
    const amount = event.shiftKey ? 1 : 0.05;
    let delta: number;
    if (event.key === "ArrowLeft" || event.key === "ArrowDown") delta = -amount;
    else if (event.key === "ArrowRight" || event.key === "ArrowUp") delta = amount;
    else if (event.key === "Home") delta = -duration;
    else if (event.key === "End") delta = duration;
    else return;
    event.preventDefault();
    onChange(moveVideoRange(value, duration, mode, delta));
  }
  const start = duration > 0 ? (value.start / duration) * 100 : 0;
  const end = duration > 0 ? (value.end / duration) * 100 : 100;
  return (
    <fieldset disabled={disabled} className="my-4 rounded border border-border p-3">
      <legend className="px-1 text-xs font-medium">{t("common.videoClip")}</legend>
      <p className="text-xs text-muted-foreground">{t("files.dragTheTwoHandlesToChooseAnyTime")}</p>
      <fieldset
        ref={track}
        aria-label={t("files.videoClipTimeline")}
        className="relative mx-2 my-4 h-8 rounded bg-muted"
      >
        <button
          type="button"
          aria-label={t("files.moveSelectedVideoRange")}
          className="absolute inset-y-0 min-w-px touch-none bg-primary/25 focus-visible:outline-2 focus-visible:outline-ring"
          style={{ left: `${start}%`, width: `${end - start}%` }}
          onPointerDown={(event) => begin(event, "move")}
          onPointerMove={move}
          onPointerUp={() => {
            drag.current = null;
          }}
          onPointerCancel={() => {
            drag.current = null;
          }}
          onKeyDown={(event) => key(event, "move")}
        />
        {(["start", "end"] as const).map((mode) => (
          <button
            key={mode}
            type="button"
            role="slider"
            aria-label={t("common.clip", { 0: mode })}
            aria-valuemin={mode === "start" ? 0 : value.start + 0.05}
            aria-valuemax={mode === "start" ? value.end - 0.05 : duration}
            aria-valuenow={value[mode]}
            aria-valuetext={t("common.seconds", { 0: value[mode].toFixed(3) })}
            className="absolute inset-y-[-4px] w-4 -translate-x-1/2 touch-none rounded border-2 border-background bg-primary shadow focus-visible:outline-2 focus-visible:outline-ring"
            style={{ left: `${mode === "start" ? start : end}%` }}
            onPointerDown={(event) => begin(event, mode)}
            onPointerMove={move}
            onPointerUp={() => {
              drag.current = null;
            }}
            onPointerCancel={() => {
              drag.current = null;
            }}
            onKeyDown={(event) => key(event, mode)}
          />
        ))}
      </fieldset>
      <div className="flex flex-wrap items-center justify-between gap-2 text-xs tabular-nums">
        <span>
          {value.start.toFixed(3)} {t("common.sLabel")} {value.end.toFixed(3)}{" "}
          {t("common.sLabelText")} {(value.end - value.start).toFixed(3)} {t("common.sSelected")}
        </span>
        <button
          type="button"
          className="rounded border border-input px-2 py-1 hover:bg-muted"
          onClick={onPreview}
        >
          {t("files.previewSelectedClip")}
        </button>
      </div>
    </fieldset>
  );
}
