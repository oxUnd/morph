import { Loader2, Paperclip, X } from "lucide-react";
import { type PointerEvent, useEffect, useRef, useState } from "react";
import { Button } from "@/components/ui/button";
import { Dialog } from "@/components/ui/dialog";
import { Input } from "@/components/ui/input";
import { quantity, useMessages, valueLabel } from "@/i18n";
import { errorMessage } from "@/lib/api";
import {
  type Crop,
  captureImage,
  captureName,
  fullCrop,
  mediaKind,
  normalizedCrop,
  type VideoClip,
  type VideoRange,
} from "@/lib/media-selection";
import { AttachmentUploadError } from "@/lib/message-files";
import { VideoClipRange } from "./video-clip-range";

function useObjectUrl(file: File) {
  const [url, setUrl] = useState("");
  useEffect(() => {
    const next = URL.createObjectURL(file);
    setUrl(next);
    return () => URL.revokeObjectURL(next);
  }, [file]);
  return url;
}

function FrameThumbnail({ file, onRemove }: { file: File; onRemove: () => void }) {
  const t = useMessages();

  const url = useObjectUrl(file);
  return (
    <li className="relative w-28 shrink-0">
      <img src={url || undefined} alt={file.name} className="h-20 w-full rounded object-contain" />
      <button
        type="button"
        aria-label={t("common.removeWithValue", { 0: file.name })}
        onClick={onRemove}
        className="absolute right-0 top-0 rounded bg-background p-1"
      >
        <X className="size-3" />
      </button>
      <p className="truncate text-xs" title={file.name}>
        {file.name}
      </p>
    </li>
  );
}

function CropField({
  name,
  value,
  onChange,
}: {
  name: keyof Crop;
  value: number;
  onChange: (value: number) => void;
}) {
  const t = useMessages();

  const [editing, setEditing] = useState(false);
  const [draft, setDraft] = useState(String(value));
  const extent = name === "width" || name === "height";
  return (
    <label className="text-xs capitalize">
      {valueLabel(name)}
      <Input
        density="compact"
        type="number"
        aria-label={t("chat.cropPercent", { 0: valueLabel(name) })}
        min={extent ? 0.1 : 0}
        max={extent ? 100 : 99.9}
        step={0.1}
        value={editing ? draft : value}
        className="mt-1"
        onFocus={() => {
          setDraft(String(value));
          setEditing(true);
        }}
        onBlur={() => setEditing(false)}
        onChange={(event) => {
          const text = event.target.value;
          setDraft(text);
          if (text !== "" && Number.isFinite(Number(text))) onChange(Number(text));
        }}
      />
    </label>
  );
}

function AttachmentEditor({
  file,
  remaining,
  onUpload,
  onClose,
}: {
  file: File;
  remaining: number;
  onUpload: (files: File[], clip?: VideoClip) => Promise<void>;
  onClose: () => void;
}) {
  const t = useMessages();

  const dialog = useRef<HTMLDialogElement>(null);
  const image = useRef<HTMLImageElement>(null);
  const video = useRef<HTMLVideoElement>(null);
  const drag = useRef<{ x: number; y: number } | null>(null);
  const [crop, setCrop] = useState<Crop>(fullCrop);
  const [ready, setReady] = useState(false);
  const [time, setTime] = useState(0);
  const [duration, setDuration] = useState(0);
  const [clipRange, setClipRange] = useState<VideoRange | null>(null);
  const preview = useRef<VideoRange | null>(null);
  const [seeking, setSeeking] = useState(false);
  const [frames, setFrames] = useState<File[]>([]);
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState("");
  const [retry, setRetry] = useState<File[] | null>(null);
  const [retryClip, setRetryClip] = useState<VideoClip | undefined>();
  const frameSequence = useRef(0);
  const url = useObjectUrl(file);
  const kind = mediaKind(file);

  useEffect(() => {
    dialog.current?.showModal();
  }, []);

  function point(event: PointerEvent<HTMLButtonElement>) {
    const rect = event.currentTarget.getBoundingClientRect();
    return {
      x: ((event.clientX - rect.left) / rect.width) * 100,
      y: ((event.clientY - rect.top) / rect.height) * 100,
    };
  }

  async function upload(selected: File[], clip?: VideoClip) {
    setBusy(true);
    setError("");
    setRetry(selected);
    setRetryClip(clip);
    try {
      if (clip) await onUpload(selected, clip);
      else await onUpload(selected);
      onClose();
    } catch (failure) {
      setRetry(failure instanceof AttachmentUploadError ? failure.remaining : null);
      setError(errorMessage(failure));
    } finally {
      setBusy(false);
    }
  }

  async function capture() {
    setBusy(true);
    setError("");
    try {
      const source = kind === "video" ? video.current : image.current;
      if (!source) throw new Error(t("chat.mediaIsUnavailable"));
      if (source instanceof HTMLVideoElement) {
        preview.current = null;
        source.pause();
        if (source.seeking || source.readyState < 2)
          throw new Error(t("chat.waitForTheSelectedVideoFrameToFinish"));
      }
      const name =
        source instanceof HTMLVideoElement
          ? captureName(
              file.name,
              `frame-${source.currentTime.toFixed(3)}s-${++frameSequence.current}`,
            )
          : captureName(file.name, "crop");
      const selected = await captureImage(source, crop, name);
      if (kind === "video") setFrames((current) => [...current, selected]);
      else await upload([selected]);
    } catch (failure) {
      setError(errorMessage(failure));
    } finally {
      setBusy(false);
    }
  }

  function loadedDuration() {
    const length = video.current?.duration ?? 0;
    if (!Number.isFinite(length) || length <= 0) return;
    setDuration(length);
    setClipRange((current) => current ?? { start: 0, end: length });
  }

  function previewClip() {
    const source = video.current;
    if (!source || !clipRange) return;
    preview.current = clipRange;
    source.currentTime = clipRange.start;
    setTime(clipRange.start);
    void source.play().catch((failure) => {
      preview.current = null;
      setError(errorMessage(failure));
    });
  }

  return (
    <Dialog
      ref={dialog}
      aria-labelledby="attachment-title"
      className="w-[min(92vw,800px)]"
      onCancel={(event) => {
        event.preventDefault();
        if (!busy) onClose();
      }}
    >
      <div className="mb-3 flex items-start gap-2">
        <div className="min-w-0 flex-1">
          <h2 id="attachment-title" className="break-words text-sm font-medium">
            {file.name}
          </h2>
          <p className="text-xs text-muted-foreground">
            {remaining > 1 ? t("chat.filesRemaining", { 0: remaining }) : ""}
            {(file.size / 1024 / 1024).toFixed(2)} MiB
          </p>
        </div>
        <Button
          variant="ghost"
          size="icon-sm"
          aria-label={t("chat.skipAttachment")}
          disabled={busy}
          onClick={onClose}
        >
          <X />
        </Button>
      </div>
      {kind === "image" && (
        <>
          <p className="mb-2 text-xs text-muted-foreground">
            {t("chat.dragOverTheImageToSelectARegion")}
          </p>
          <button
            type="button"
            aria-label={t("chat.selectImageRegionByDragging")}
            disabled={busy || !ready}
            className="relative mx-auto block max-w-full touch-none overflow-hidden"
            onPointerDown={(event) => {
              if (!ready) return;
              event.currentTarget.setPointerCapture(event.pointerId);
              drag.current = point(event);
              setCrop(fullCrop);
            }}
            onPointerMove={(event) => {
              if (drag.current) setCrop(normalizedCrop(drag.current, point(event)));
            }}
            onPointerUp={(event) => {
              if (drag.current) {
                const next = normalizedCrop(drag.current, point(event));
                setCrop(next.width >= 0.1 && next.height >= 0.1 ? next : fullCrop);
              }
              drag.current = null;
            }}
            onPointerCancel={() => {
              drag.current = null;
              setCrop(fullCrop);
            }}
          >
            <img
              ref={image}
              src={url || undefined}
              alt={t("chat.previewOf", { 0: file.name })}
              draggable={false}
              className="max-h-[42dvh] max-w-full select-none object-contain"
              onLoad={() => setReady(true)}
              onError={() => setError(t("chat.thisImageCannotBePreviewedYouCanStill"))}
            />
            <span
              className="pointer-events-none absolute border-2 border-primary bg-primary/15"
              style={{
                left: `${crop.x}%`,
                top: `${crop.y}%`,
                width: `${crop.width}%`,
                height: `${crop.height}%`,
              }}
            />
          </button>
        </>
      )}
      {kind === "video" && (
        <>
          {/* Local object URLs need no authenticated media requests. */}
          {/* biome-ignore lint/a11y/useMediaCaption: this is a local video frame selector */}
          <video
            ref={video}
            src={url || undefined}
            controls
            playsInline
            preload="auto"
            className="mx-auto max-h-[42dvh] max-w-full"
            onLoadedData={() => {
              setReady(true);
              loadedDuration();
            }}
            onDurationChange={loadedDuration}
            onSeeking={() => setSeeking(true)}
            onSeeked={() => setSeeking(false)}
            onTimeUpdate={() => {
              const source = video.current;
              if (!source) return;
              if (preview.current && source.currentTime >= preview.current.end) {
                source.pause();
                source.currentTime = preview.current.end;
                preview.current = null;
              }
              setTime(source.currentTime);
            }}
            onEnded={() => {
              preview.current = null;
            }}
            onError={() => setError(t("chat.thisVideoCannotBePreviewedByYourBrowser"))}
          />
          {clipRange && (
            <VideoClipRange
              duration={duration}
              value={clipRange}
              disabled={!ready || busy || retry !== null}
              onChange={(range) => {
                preview.current = null;
                video.current?.pause();
                setClipRange(range);
              }}
              onPreview={previewClip}
            />
          )}
          <label className="mt-3 block text-xs">
            {t("chat.framePosition")} {time.toFixed(3)} {t("common.s")}
            <Input
              aria-label={t("chat.videoFramePosition")}
              type="range"
              min={0}
              max={duration}
              step={0.001}
              value={Math.min(time, duration)}
              disabled={!ready || busy}
              className="mt-2 w-full"
              onChange={(event) => {
                if (!video.current) return;
                preview.current = null;
                video.current.pause();
                const next = Number(event.target.value);
                setTime(next);
                if (video.current.currentTime !== next || video.current.seeking) {
                  setSeeking(true);
                  video.current.currentTime = next;
                }
              }}
            />
          </label>
          <p className="mt-2 text-xs text-muted-foreground">
            {t("chat.pauseAtAMomentAndAddItsFrame")}
          </p>
        </>
      )}
      {kind !== "file" && (
        <fieldset
          disabled={busy || !ready || retry !== null}
          className="my-3 grid grid-cols-2 gap-2 sm:grid-cols-4"
        >
          <legend className="mb-1 text-xs">{t("chat.captureRegion")}</legend>
          {(["x", "y", "width", "height"] as const).map((key) => (
            <CropField
              key={key}
              name={key}
              value={crop[key]}
              onChange={(value) => {
                setCrop((current) => {
                  const next = {
                    ...current,
                    [key]: Math.max(
                      key === "width" || key === "height" ? 0.1 : 0,
                      Math.min(key === "x" || key === "y" ? 99.9 : 100, value),
                    ),
                  };
                  next.width = Math.min(next.width, 100 - next.x);
                  next.height = Math.min(next.height, 100 - next.y);
                  return next;
                });
              }}
            />
          ))}
        </fieldset>
      )}
      {frames.length > 0 && (
        <ul aria-label={t("chat.selectedVideoFrames")} className="my-3 flex gap-2 overflow-x-auto">
          {frames.map((frame, index) => (
            <FrameThumbnail
              key={frame.name}
              file={frame}
              onRemove={() => {
                if (!busy && !retry)
                  setFrames((current) => current.filter((_, position) => position !== index));
              }}
            />
          ))}
        </ul>
      )}
      {error && (
        <p role="alert" className="my-3 text-xs text-destructive">
          {error}
        </p>
      )}
      <div className="mt-4 flex flex-wrap justify-end gap-2">
        {busy ? (
          <span role="status" className="flex items-center gap-2 text-xs">
            <Loader2 className="size-4 animate-spin" />
            {t("chat.preparingAttachment")}
          </span>
        ) : retry ? (
          <Button onClick={() => void upload(retry, retryClip)}>
            {t("chat.retryRemainingUploads")}
          </Button>
        ) : (
          <>
            <Button variant="outline" onClick={() => void upload([file])}>
              {t("chat.attachOriginal")}
            </Button>
            {kind === "image" && (
              <Button
                disabled={!ready || crop.width <= 0 || crop.height <= 0}
                onClick={() => void capture()}
              >
                {t("chat.attachSelectedRegion")}
              </Button>
            )}
            {kind === "video" && (
              <>
                <Button
                  disabled={
                    !ready ||
                    !clipRange ||
                    clipRange.end - clipRange.start + 1e-9 < 0.05 ||
                    crop.width <= 0 ||
                    crop.height <= 0
                  }
                  onClick={() => {
                    if (!clipRange) return;
                    preview.current = null;
                    video.current?.pause();
                    void upload([file], { ...clipRange, crop });
                  }}
                >
                  {t("chat.attachSelectedClip")}
                </Button>
                <Button
                  variant="outline"
                  disabled={
                    !ready || seeking || frames.length >= 16 || crop.width <= 0 || crop.height <= 0
                  }
                  onClick={() => void capture()}
                >
                  {t("chat.addCurrentFrame")}
                </Button>
                <Button disabled={!frames.length} onClick={() => void upload([...frames])}>
                  {frames.length
                    ? quantity("chat.attachFrames", frames.length)
                    : t("chat.attachSelected")}
                </Button>
              </>
            )}
          </>
        )}
      </div>
    </Dialog>
  );
}

export function AttachmentPicker({
  disabled,
  onUpload,
}: {
  disabled: boolean;
  onUpload: (files: File[], clip?: VideoClip) => Promise<void>;
}) {
  const t = useMessages();

  const input = useRef<HTMLInputElement>(null);
  const [queue, setQueue] = useState<File[]>([]);
  return (
    <>
      <Input
        ref={input}
        type="file"
        multiple
        className="hidden"
        aria-label={t("chat.chooseFilesImagesOrVideos")}
        onChange={(event) => {
          setQueue(Array.from(event.target.files ?? []));
          event.target.value = "";
        }}
      />
      <Button
        type="button"
        variant="ghost"
        size="icon-sm"
        aria-label={t("chat.uploadFilesImagesOrVideos")}
        disabled={disabled || queue.length > 0}
        onClick={() => input.current?.click()}
      >
        <Paperclip />
      </Button>
      {queue[0] && (
        <AttachmentEditor
          key={`${queue[0].name}:${queue.length}`}
          file={queue[0]}
          remaining={queue.length}
          onUpload={onUpload}
          onClose={() => setQueue((current) => current.slice(1))}
        />
      )}
    </>
  );
}
