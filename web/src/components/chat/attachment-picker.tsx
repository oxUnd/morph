import { Camera, Loader2, Paperclip, RotateCcw, Scissors, X } from "lucide-react";
import { lazy, Suspense, useEffect, useRef, useState } from "react";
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
  type VideoClip,
  type VideoRange,
} from "@/lib/media-selection";
import { AttachmentUploadError } from "@/lib/message-files";
import { rawUploadLimit, resumable } from "@/lib/upload-queue";

const VideoTiming = lazy(() => import("@/components/files/video-timing"));
const AttachmentImageCrop = lazy(() => import("./attachment-image-crop"));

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

interface AttachmentEditorProps {
  file: File;
  remaining: number;
  onUpload: (files: File[], clip?: VideoClip) => Promise<void>;
  onAttachAll: () => void;
  onClose: () => void;
}

function AttachmentEditor({
  file,
  remaining,
  onUpload,
  onAttachAll,
  onClose,
}: AttachmentEditorProps) {
  const t = useMessages();

  const dialog = useRef<HTMLDialogElement>(null);
  const image = useRef<HTMLImageElement>(null);
  const video = useRef<HTMLVideoElement>(null);
  const [crop, setCrop] = useState<Crop>(fullCrop);
  const [ready, setReady] = useState(false);
  const [time, setTime] = useState(0);
  const [trim, setTrim] = useState(false);
  const [clipRange, setClipRange] = useState<VideoRange | null>(null);
  const [blocked, setBlocked] = useState(true);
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

  async function upload(selected: File[], clip?: VideoClip) {
    video.current?.pause();
    setBusy(true);
    setError("");
    setRetry(selected);
    setRetryClip(clip);
    // A native modal makes the shared transfer controls inert while open.
    const background = !clip && selected.some(resumable);
    if (background) dialog.current?.close();
    try {
      if (clip) await onUpload(selected, clip);
      else await onUpload(selected);
      onClose();
    } catch (failure) {
      if (background) dialog.current?.showModal();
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
        source.pause();
        if (source.seeking || source.readyState < 2)
          throw new Error(t("chat.waitForTheSelectedVideoFrameToFinish"));
      }
      const name =
        source instanceof HTMLVideoElement
          ? captureName(file.name, `frame-${time.toFixed(3)}s-${++frameSequence.current}`)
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

  const editing = ready && !busy && !retry;
  const hasCrop = crop.width < 100 || crop.height < 100;
  const validCrop = crop.width > 0 && crop.height > 0;

  return (
    <Dialog
      ref={dialog}
      aria-labelledby="attachment-title"
      className="w-[min(94vw,680px)] max-sm:p-3"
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
        <Suspense fallback={<p>{t("common.loading")}</p>}>
          <AttachmentImageCrop
            image={image}
            src={url}
            name={file.name}
            crop={crop}
            disabled={!editing}
            onChange={setCrop}
            onReady={() => setReady(true)}
            onError={() => setError(t("chat.thisImageCannotBePreviewedYouCanStill"))}
          />
          {ready && !hasCrop && (
            <p className="mt-2 text-xs text-muted-foreground">
              {t("chat.dragOverTheImageToSelectARegion")}
            </p>
          )}
        </Suspense>
      )}
      {kind === "video" && (
        <Suspense fallback={<p>{t("common.loading")}</p>}>
          <div className="mb-3 flex gap-1 rounded-lg bg-muted p-1">
            {[false, true].map((clip) => (
              <Button
                key={clip ? "clip" : "frame"}
                type="button"
                size="sm"
                variant={trim === clip ? "outline" : "ghost"}
                aria-pressed={trim === clip}
                className="flex-1"
                disabled={!editing || (blocked && !(trim && clipRange && clipRange.end < 0.05))}
                onClick={() => setTrim(clip)}
              >
                {clip ? <Scissors /> : <Camera />}
                {clip ? t("common.trimVideo") : t("common.extractFrame")}
              </Button>
            ))}
          </div>
          <VideoTiming
            src={url}
            name={file.name}
            videoRef={video}
            layout="upload"
            disabled={busy || !!retry}
            start={trim ? (clipRange?.start ?? 0) : time}
            length={trim && clipRange ? clipRange.end - clipRange.start : undefined}
            onReady={(duration) => {
              setReady(duration > 0);
              if (duration) setClipRange((current) => current ?? { start: 0, end: duration });
            }}
            onChange={({ start_time, duration }) => {
              if (duration === undefined) setTime(start_time);
              else
                setClipRange({
                  start: start_time,
                  end: Number((start_time + duration).toFixed(6)),
                });
            }}
            onBlocked={setBlocked}
          />
        </Suspense>
      )}
      {ready && (
        <div className="mt-3 flex items-start gap-2">
          <details className="min-w-0 flex-1">
            <summary className="w-fit cursor-pointer py-1 text-xs text-muted-foreground hover:text-foreground">
              {t("chat.captureRegion")}
            </summary>
            <fieldset disabled={!editing} className="mt-1 grid grid-cols-2 gap-2 sm:grid-cols-4">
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
          </details>
          {hasCrop && (
            <Button
              type="button"
              variant="ghost"
              size="xs"
              disabled={!editing}
              onClick={() => setCrop(fullCrop)}
            >
              <RotateCcw />
              {t("chat.resetCrop")}
            </Button>
          )}
        </div>
      )}
      {!trim && frames.length > 0 && (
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
      {trim && file.size > rawUploadLimit && (
        <p className="mt-3 text-xs text-muted-foreground">{t("chat.clipSourceLimit")}</p>
      )}
      {error && (
        <p role="alert" className="my-3 text-xs text-destructive">
          {error}
        </p>
      )}
      <div className="mt-4 flex flex-wrap items-center justify-end gap-2">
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
            {remaining > 1 && (
              <Button variant="ghost" size="compact" className="mr-auto" onClick={onAttachAll}>
                {t("chat.attachAllOriginals")}
              </Button>
            )}
            <Button
              variant={
                (kind === "image" && hasCrop) || (kind === "video" && ready) ? "outline" : "default"
              }
              onClick={() => void upload([file])}
            >
              {t("chat.attachOriginal")}
            </Button>
            {kind === "image" && hasCrop && (
              <Button disabled={!ready || !validCrop} onClick={() => void capture()}>
                {t("chat.attachSelectedRegion")}
              </Button>
            )}
            {kind === "video" &&
              ready &&
              (trim ? (
                <Button
                  disabled={
                    blocked ||
                    file.size > rawUploadLimit ||
                    !clipRange ||
                    clipRange.end - clipRange.start + 1e-9 < 0.05 ||
                    !validCrop
                  }
                  onClick={() => {
                    if (clipRange) void upload([file], { ...clipRange, crop });
                  }}
                >
                  {t("chat.attachSelectedClip")}
                </Button>
              ) : (
                <>
                  <Button
                    variant={frames.length ? "outline" : "default"}
                    disabled={blocked || frames.length >= 16 || !validCrop}
                    onClick={() => void capture()}
                  >
                    {t("chat.addCurrentFrame")}
                  </Button>
                  {frames.length > 0 && (
                    <Button onClick={() => void upload([...frames])}>
                      {quantity("chat.attachFrames", frames.length)}
                    </Button>
                  )}
                </>
              ))}
          </>
        )}
      </div>
    </Dialog>
  );
}

export function AttachmentPicker({
  disabled,
  onSelect,
  editor,
}: {
  disabled: boolean;
  onSelect: (files: File[]) => void;
  editor?: AttachmentEditorProps & { id: string };
}) {
  const t = useMessages();
  const input = useRef<HTMLInputElement>(null);
  return (
    <>
      <Input
        ref={input}
        type="file"
        disabled={disabled || !!editor}
        multiple
        className="hidden"
        aria-label={t("chat.chooseFilesImagesOrVideos")}
        onChange={(event) => {
          onSelect(Array.from(event.target.files ?? []));
          event.target.value = "";
        }}
      />
      <Button
        type="button"
        variant="ghost"
        size="sm"
        className="gap-1.5 rounded-lg px-2 text-muted-foreground"
        title={t("chat.uploadFilesImagesOrVideos")}
        aria-label={t("chat.uploadFilesImagesOrVideos")}
        disabled={disabled || !!editor}
        onClick={() => input.current?.click()}
      >
        <Paperclip />
        <span className="hidden @min-[420px]/composer:inline">{t("chat.attachFiles")}</span>
      </Button>
      {editor && <AttachmentEditor key={editor.id} {...editor} />}
    </>
  );
}
