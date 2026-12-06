import { Loader2, Paperclip, X } from "lucide-react";
import { type PointerEvent, useEffect, useRef, useState } from "react";
import { Button } from "@/components/ui/button";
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
  const url = useObjectUrl(file);
  return (
    <li className="relative w-28 shrink-0">
      <img src={url || undefined} alt={file.name} className="h-20 w-full rounded object-contain" />
      <button
        type="button"
        aria-label={`Remove ${file.name}`}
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
  const [editing, setEditing] = useState(false);
  const [draft, setDraft] = useState(String(value));
  const extent = name === "width" || name === "height";
  return (
    <label className="text-xs capitalize">
      {name}
      <input
        type="number"
        aria-label={`Crop ${name} percent`}
        min={extent ? 0.1 : 0}
        max={extent ? 100 : 99.9}
        step={0.1}
        value={editing ? draft : value}
        className="mt-1 w-full rounded border border-input bg-background p-1"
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
      if (!source) throw new Error("Media is unavailable.");
      if (source instanceof HTMLVideoElement) {
        preview.current = null;
        source.pause();
        if (source.seeking || source.readyState < 2)
          throw new Error("Wait for the selected video frame to finish loading.");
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
    <dialog
      ref={dialog}
      aria-labelledby="attachment-title"
      className="m-auto max-h-[90dvh] w-[min(92vw,800px)] overflow-y-auto rounded-lg border border-border bg-background p-5 text-foreground shadow-xl backdrop:bg-black/60"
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
            {remaining > 1 ? `${remaining} files remaining · ` : ""}
            {(file.size / 1024 / 1024).toFixed(2)} MiB
          </p>
        </div>
        <Button
          variant="ghost"
          size="icon-sm"
          aria-label="Skip attachment"
          disabled={busy}
          onClick={onClose}
        >
          <X />
        </Button>
      </div>
      {kind === "image" && (
        <>
          <p className="mb-2 text-xs text-muted-foreground">
            Drag over the image to select a region, or enter percentages below.
          </p>
          <button
            type="button"
            aria-label="Select image region by dragging"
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
              alt={`Preview of ${file.name}`}
              draggable={false}
              className="max-h-[42dvh] max-w-full select-none object-contain"
              onLoad={() => setReady(true)}
              onError={() =>
                setError("This image cannot be previewed. You can still attach the original.")
              }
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
            onError={() =>
              setError(
                "This video cannot be previewed by your browser. You can still attach the original.",
              )
            }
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
            Frame position: {time.toFixed(3)} s
            <input
              aria-label="Video frame position"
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
            Pause at a moment and add its frame. Repeat to select several frames. Percentages below
            can crop each captured frame or the exported video clip.
          </p>
        </>
      )}
      {kind !== "file" && (
        <fieldset
          disabled={busy || !ready || retry !== null}
          className="my-3 grid grid-cols-2 gap-2 sm:grid-cols-4"
        >
          <legend className="mb-1 text-xs">Capture region (%)</legend>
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
        <ul aria-label="Selected video frames" className="my-3 flex gap-2 overflow-x-auto">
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
            Preparing attachment…
          </span>
        ) : retry ? (
          <Button onClick={() => void upload(retry, retryClip)}>Retry remaining uploads</Button>
        ) : (
          <>
            <Button variant="outline" onClick={() => void upload([file])}>
              Attach original
            </Button>
            {kind === "image" && (
              <Button
                disabled={!ready || crop.width <= 0 || crop.height <= 0}
                onClick={() => void capture()}
              >
                Attach selected region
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
                  Attach selected clip
                </Button>
                <Button
                  variant="outline"
                  disabled={
                    !ready || seeking || frames.length >= 16 || crop.width <= 0 || crop.height <= 0
                  }
                  onClick={() => void capture()}
                >
                  Add current frame
                </Button>
                <Button disabled={!frames.length} onClick={() => void upload([...frames])}>
                  Attach {frames.length || "selected"} {frames.length === 1 ? "frame" : "frames"}
                </Button>
              </>
            )}
          </>
        )}
      </div>
    </dialog>
  );
}

export function AttachmentPicker({
  disabled,
  onUpload,
}: {
  disabled: boolean;
  onUpload: (files: File[], clip?: VideoClip) => Promise<void>;
}) {
  const input = useRef<HTMLInputElement>(null);
  const [queue, setQueue] = useState<File[]>([]);
  return (
    <>
      <input
        ref={input}
        type="file"
        multiple
        className="hidden"
        aria-label="Choose files, images or videos"
        onChange={(event) => {
          setQueue(Array.from(event.target.files ?? []));
          event.target.value = "";
        }}
      />
      <Button
        type="button"
        variant="ghost"
        size="icon-sm"
        aria-label="Upload files, images or videos"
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
