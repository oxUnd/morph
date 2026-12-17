import * as Popover from "@radix-ui/react-popover";
import { X } from "lucide-react";
import { useEffect, useLayoutEffect, useRef, useState } from "react";
import { FileHoverPreview, isVisualFile } from "@/components/files/file-hover-preview";
import { FileThumbnail } from "@/components/files/file-thumbnail";
import { Button, buttonVariants } from "@/components/ui/button";
import { CloseButton } from "@/components/ui/close-button";
import { PopoverContent } from "@/components/ui/popover";
import { useMessages, valueLabel } from "@/i18n";
import { isHeif, type ManagedFile } from "@/lib/files";
import { type DraftResource, fileResource } from "@/lib/input-resources";
import type { DraftFile } from "@/lib/message-files";
import { cn, formatBytes } from "@/lib/utils";
import { ResourceIcon, ResourceLink } from "./resource-link";

const COUNT_CLASS = "min-w-10 rounded-xl px-2 tabular-nums";
const IMAGE_WIDTH = "w-16";
const FILE_WIDTH = "min-w-40";

function isImage(file?: ManagedFile) {
  return !!file && (file.mime.startsWith("image/") || isHeif(file));
}

function fileDetails(file: ManagedFile) {
  const extension = file.name.match(/\.([a-z0-9]{1,10})$/i)?.[1];
  const family = file.mime.split("/")[0];
  const format =
    extension?.toUpperCase() ??
    valueLabel(["image", "video", "audio"].includes(family) ? family : "file");
  return `${format} · ${formatBytes(file.size_bytes)}`;
}

function Attachment({
  attachment: { id, resource },
  sessionId,
  compact,
  gallery = false,
  onRemove,
  onPreview,
}: {
  attachment: DraftResource;
  sessionId?: string;
  compact: boolean;
  gallery?: boolean;
  onRemove?: (id: string) => void;
  onPreview?: () => void;
}) {
  const t = useMessages();
  const file = resource.file;
  const thumbnail = file && (isImage(file) || /^(video|audio)\//.test(file.mime));
  return (
    <li
      title={
        sessionId && file && isVisualFile(file)
          ? undefined
          : `${resource.name} · ${valueLabel(resource.kind)}`
      }
      className={cn(
        "relative flex min-w-0 items-center rounded-xl",
        compact ? (gallery ? "flex-col p-2" : [IMAGE_WIDTH, "shrink-0"]) : "gap-1 bg-muted p-1.5",
        !compact && !gallery && [FILE_WIDTH, "max-w-sm only:min-w-0"],
      )}
    >
      <ResourceLink
        resource={resource}
        className={cn(
          "group/poster flex min-w-0 flex-1 items-center gap-2 rounded-lg text-left text-foreground no-underline hover:text-primary hover:no-underline",
          compact && "w-full flex-col gap-1",
        )}
        onOpen={onPreview}
      >
        {sessionId && file && thumbnail ? (
          <FileHoverPreview sessionId={sessionId} reference={file}>
            <FileThumbnail
              sessionId={sessionId}
              file={file}
              className={cn(
                "rounded-lg bg-background [&_img]:object-cover",
                compact ? "size-16" : "size-10",
              )}
            />
          </FileHoverPreview>
        ) : (
          <span
            className={cn(
              "flex shrink-0 items-center justify-center rounded-lg bg-primary/10 text-primary",
              compact ? "size-16" : "size-10",
            )}
          >
            <ResourceIcon kind={resource.kind} className="size-5" />
          </span>
        )}
        <span className={cn("min-w-0 max-w-full", compact && !gallery && "sr-only")}>
          <span className="block truncate text-detail font-medium leading-5" title={resource.name}>
            {resource.name}
          </span>
          {!compact && (
            <span
              className="block truncate text-caption leading-4 text-muted-foreground"
              aria-hidden={file ? true : undefined}
            >
              {file ? fileDetails(file) : valueLabel(resource.kind)}
              {resource.count !== undefined ? t("canvas.cards", { count: resource.count }) : ""}
            </span>
          )}
        </span>
      </ResourceLink>
      {onRemove && (
        <Button
          type="button"
          variant="ghost"
          size="icon-xs"
          className={cn(
            "rounded-full text-muted-foreground hover:bg-background hover:text-foreground",
            compact && "absolute right-0 top-0 bg-background/95",
          )}
          aria-label={t("common.removeWithValue", { 0: resource.name })}
          onClick={() => onRemove(id)}
        >
          <X />
        </Button>
      )}
    </li>
  );
}

export function ComposerAttachments({
  files: uploaded,
  resources = [],
  sessionId,
  onRemove,
}: {
  files: DraftFile[];
  resources?: DraftResource[];
  sessionId?: string;
  onRemove?: (id: string) => void;
}) {
  const t = useMessages();

  const files = [
    ...uploaded.map(({ id, file }) => ({ id, resource: fileResource(file) })),
    ...resources,
  ];
  const compact = files.length > 1 && files.every(({ resource }) => isImage(resource.file));
  const [open, setOpen] = useState(false);
  const container = useRef<HTMLDivElement>(null);
  const thumbnailSize = useRef<HTMLSpanElement>(null);
  const countSize = useRef<HTMLSpanElement>(null);
  const [capacity, setCapacity] = useState(0);
  const visibleCount = files.length === 1 ? 1 : Math.min(capacity, files.length);
  const hiddenCount = files.length - visibleCount;
  const overflow = hiddenCount > 0;
  useLayoutEffect(() => {
    const row = container.current;
    const thumbnail = thumbnailSize.current;
    const count = countSize.current;
    if (!row || !thumbnail || !count) return;
    const measure = () => {
      const available = row.getBoundingClientRect().width;
      const itemWidth = thumbnail.getBoundingClientRect().width;
      if (!available || !itemWidth) return;
      const gap = Number.parseFloat(getComputedStyle(row).columnGap) || 0;
      const allWidth = files.length * itemWidth + Math.max(0, files.length - 1) * gap;
      const countWidth = count.getBoundingClientRect().width;
      const next =
        allWidth <= available
          ? files.length
          : Math.max(0, Math.floor((available - countWidth) / (itemWidth + gap)));
      setCapacity(next);
    };
    measure();
    const observer = typeof ResizeObserver === "undefined" ? null : new ResizeObserver(measure);
    for (const element of [row, thumbnail, count]) observer?.observe(element);
    window.addEventListener("resize", measure);
    return () => {
      observer?.disconnect();
      window.removeEventListener("resize", measure);
    };
  }, [files.length]);
  useEffect(() => {
    if (!overflow) setOpen(false);
  }, [overflow]);
  if (!files.length) return null;
  return (
    <div ref={container} className="relative mb-2 flex w-full min-w-0 items-center gap-2">
      <div
        aria-hidden="true"
        inert
        className="invisible absolute flex max-w-full items-center gap-2 overflow-hidden"
      >
        <span ref={thumbnailSize} className={cn("shrink-0", compact ? IMAGE_WIDTH : FILE_WIDTH)} />
        <span
          ref={countSize}
          className={cn(buttonVariants({ variant: "outline", size: "lg" }), COUNT_CLASS)}
        >
          +{hiddenCount || 1}
        </span>
      </div>
      <ul
        aria-label={t("chat.attachedFiles")}
        hidden={!visibleCount}
        className={cn("flex min-w-0 gap-2", !visibleCount && "hidden")}
      >
        {files.slice(0, visibleCount).map((attachment) => (
          <Attachment
            key={attachment.id}
            attachment={attachment}
            sessionId={sessionId}
            compact={compact}
            onRemove={onRemove}
          />
        ))}
      </ul>
      {overflow && (
        <Popover.Root open={open} onOpenChange={setOpen}>
          <Popover.Trigger asChild>
            <Button
              type="button"
              variant="outline"
              size="lg"
              className={COUNT_CLASS}
              aria-label={t("chat.viewAllAttachments", { 0: files.length })}
            >
              +{hiddenCount}
            </Button>
          </Popover.Trigger>
          <PopoverContent
            aria-label={t("chat.allAttachments")}
            side="top"
            align="end"
            className="flex max-h-[min(24rem,var(--radix-popover-content-available-height))] w-[min(25rem,calc(100vw-1.5rem))] flex-col overflow-hidden"
          >
            <div className="flex shrink-0 items-center justify-between gap-2 border-b border-border px-3 py-2 text-xs">
              <span>
                {files.length} {t("common.attachments")}
              </span>
              <Popover.Close asChild>
                <CloseButton aria-label={t("chat.closeAttachments")} />
              </Popover.Close>
            </div>
            <ul
              aria-label={t("chat.allAttachedFiles")}
              className={cn(
                "grid min-h-0 grid-cols-1 gap-2 overflow-auto overscroll-contain p-3",
                compact && "grid-cols-3",
              )}
            >
              {files.map((attachment) => (
                <Attachment
                  key={attachment.id}
                  attachment={attachment}
                  sessionId={sessionId}
                  compact={compact}
                  gallery
                  onRemove={onRemove}
                  onPreview={() => setOpen(false)}
                />
              ))}
            </ul>
          </PopoverContent>
        </Popover.Root>
      )}
    </div>
  );
}
