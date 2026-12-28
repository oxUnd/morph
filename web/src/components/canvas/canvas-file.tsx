import { useQuery } from "@tanstack/react-query";
import { Clapperboard, File, Maximize2 } from "lucide-react";
import { useCallback, useContext, useEffect, useRef, useState } from "react";
import { FileThumbnail } from "@/components/files/file-thumbnail";
import { VideoBadge } from "@/components/files/video-badge";
import { useFileMediaInfo } from "@/hooks/use-file-media-info";
import { useMessages } from "@/i18n";
import { api } from "@/lib/api";
import type { CanvasItem } from "@/lib/canvas";
import { useCanvas } from "@/lib/canvas-context";
import { isCut } from "@/lib/canvas-cut";
import { useFileManager } from "@/lib/file-context";
import { fileKey, isHtmlFile } from "@/lib/files";
import { mediaClock } from "@/lib/media-info";
import { cn } from "@/lib/utils";
import { OpenCut } from "./canvas-cut";
import { CanvasHtml } from "./canvas-html";

export function CanvasFile({
  sessionId,
  item,
  fitContent = false,
  onEditGeneration,
  inlineHtml = false,
}: {
  sessionId: string;
  item: Extract<CanvasItem, { kind: "file" }>;
  fitContent?: boolean;
  onEditGeneration?: () => void;
  inlineHtml?: boolean;
}) {
  const t = useMessages();

  const canvas = useCanvas();
  const shared = canvas?.shared;
  const manager = useFileManager();
  const openCut = useContext(OpenCut);
  const container = useRef<HTMLDivElement>(null);
  const [nearby, setNearby] = useState(typeof IntersectionObserver === "undefined");
  const [url, setUrl] = useState("");
  const file = item.file;
  const key = `${fileKey(file)}:${file.version ?? file.modified_at}`;
  const [intrinsic, setIntrinsic] = useState<{ key: string; ratio: number } | null>(null);
  const measureImage = useCallback(
    (size: { width: number; height: number }) => {
      if (size.width > 0 && size.height > 0) setIntrinsic({ key, ratio: size.width / size.height });
    },
    [key],
  );
  const image = file.mime.startsWith("image/");
  const video = file.mime.startsWith("video/");
  const html = inlineHtml && !shared && !manager?.canvasOnly && isHtmlFile(file);
  const info = useFileMediaInfo(sessionId, file, video && nearby && !shared).data;
  const duration = info?.duration_seconds;
  const width = info?.aspect_width ?? info?.width;
  const height = info?.aspect_height ?? info?.height;
  const ratio =
    video && width && height && width > 0 && height > 0
      ? width / height
      : intrinsic?.key === key
        ? intrinsic.ratio
        : 16 / 9;
  const query = useQuery({
    queryKey: ["canvas-file", sessionId, item.id, file.version ?? file.modified_at],
    queryFn: ({ signal }) => api.canvasFile(sessionId, item.id, signal),
    enabled: !!shared && nearby && image,
    retry: false,
    gcTime: 0,
  });
  useEffect(() => {
    if (
      (!shared && !video && !html) ||
      !container.current ||
      typeof IntersectionObserver === "undefined"
    )
      return;
    const observer = new IntersectionObserver((entries) =>
      setNearby(entries.some((entry) => entry.isIntersecting)),
    );
    observer.observe(container.current);
    return () => observer.disconnect();
  }, [shared, video, html]);
  useEffect(() => {
    if (!query.data) {
      setUrl("");
      return;
    }
    const url = URL.createObjectURL(query.data);
    setUrl(url);
    return () => URL.revokeObjectURL(url);
  }, [query.data]);
  const preview = () =>
    manager?.openCanvas ? manager.openCanvas({ itemId: item.id, file }) : manager?.open(file);
  if (html)
    return (
      <div ref={container} className="flex min-h-0 flex-1 flex-col">
        {nearby && canvas?.visible && (
          <CanvasHtml key={key} sessionId={sessionId} file={file} onOpen={preview} />
        )}
      </div>
    );
  if (openCut && !onEditGeneration && isCut(file))
    return (
      <button
        type="button"
        data-canvas-pan
        aria-label={t("cut.open")}
        onClick={() => openCut(item)}
        className="flex min-h-0 flex-1 flex-col items-center justify-center gap-3 rounded-b bg-muted hover:bg-accent"
      >
        <Clapperboard className="size-8 text-primary" />
        <span className="flex w-2/3 flex-col gap-1" aria-hidden>
          <span className="grid grid-cols-[2fr_3fr_1fr] gap-0.5">
            <span className="h-2 rounded-sm bg-primary/75" />
            <span className="rounded-sm bg-primary" />
            <span className="rounded-sm bg-primary/65" />
          </span>
          <span className="h-1.5 w-4/5 rounded-sm bg-primary/35" />
        </span>
        <span className="text-xs font-medium">{t("cut.open")}</span>
      </button>
    );
  return (
    <div
      ref={container}
      className={cn(
        "relative min-h-0 overflow-hidden rounded-b",
        fitContent ? "w-full shrink-0" : "flex-1",
      )}
      style={fitContent ? { aspectRatio: ratio } : undefined}
    >
      <button
        type="button"
        data-canvas-pan
        aria-label={
          onEditGeneration ? t("canvas.generationSettings") : t("common.preview", { 0: file.name })
        }
        className="group/poster relative flex size-full items-center justify-center bg-muted"
        onClick={onEditGeneration ?? preview}
      >
        {!shared ? (
          <FileThumbnail
            key={key}
            imageCache={canvas?.imageCache}
            sessionId={sessionId}
            file={file}
            className="size-full rounded-none [&>svg]:size-10"
            onImageSize={measureImage}
            showVideoBadge={false}
          />
        ) : image && url ? (
          <img
            src={url}
            alt={file.name}
            className="size-full object-contain"
            onLoad={(event) =>
              measureImage({
                width: event.currentTarget.naturalWidth,
                height: event.currentTarget.naturalHeight,
              })
            }
          />
        ) : video ? null : (
          <File className="size-10 text-muted-foreground" />
        )}
        {video && (
          <>
            {!onEditGeneration && <VideoBadge large />}
            <span className="pointer-events-none absolute bottom-2 right-2 rounded bg-black/75 px-1.5 py-0.5 text-caption font-medium tabular-nums text-white">
              {duration && duration > 0 ? mediaClock(duration) : t("common.video")}
            </span>
          </>
        )}
      </button>
      {onEditGeneration && (
        <button
          type="button"
          className={
            video
              ? "group/poster absolute top-1/2 left-1/2 size-11 -translate-x-1/2 -translate-y-1/2 rounded-full"
              : "absolute right-2 top-2 grid size-8 place-items-center rounded-lg bg-black/55 text-white hover:bg-black/75"
          }
          onClick={preview}
          title={t("common.preview", { 0: file.name })}
          aria-label={t("common.preview", { 0: file.name })}
        >
          {video ? <VideoBadge large /> : <Maximize2 className="size-4" />}
        </button>
      )}
      {!image && !video && (
        <span className="pointer-events-none absolute bottom-2 right-2 rounded bg-card/90 px-1.5 py-0.5 text-caption uppercase text-muted-foreground">
          {file.mime.split("/")[0] || "file"}
        </span>
      )}
    </div>
  );
}
