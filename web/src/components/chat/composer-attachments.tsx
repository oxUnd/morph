import * as Popover from "@radix-ui/react-popover";
import { X } from "lucide-react";
import { useEffect, useLayoutEffect, useRef, useState } from "react";
import { FileThumbnail } from "@/components/files/file-thumbnail";
import { Button, buttonVariants } from "@/components/ui/button";
import { isHeif } from "@/lib/files";
import { type DraftResource, fileResource } from "@/lib/input-resources";
import type { DraftFile } from "@/lib/message-files";
import { cn } from "@/lib/utils";
import { ResourceIcon, ResourceLink } from "./resource-link";

const COUNT_CLASS = "h-10 min-w-10 shrink-0 px-2 tabular-nums";

function Attachment({
  attachment: { id, resource },
  sessionId,
  variant,
  onRemove,
  onPreview,
}: {
  attachment: DraftResource;
  sessionId?: string;
  variant: "chip" | "thumbnail" | "gallery";
  onRemove?: (id: string) => void;
  onPreview?: () => void;
}) {
  const gallery = variant === "gallery";
  const file = resource.file;
  const visual = !!file && (file.mime.startsWith("image/") || isHeif(file));
  return (
    <li
      title={`${resource.name} · ${resource.kind}`}
      className={cn(
        "flex min-w-0 items-center",
        gallery
          ? "relative flex-col p-2"
          : "gap-1.5 rounded-md border border-border bg-background px-1.5 py-1 text-xs",
        variant === "chip" && "max-w-[min(12rem,100%)]",
        variant === "thumbnail" && "relative w-16 shrink-0 flex-col gap-0.5 p-0.5",
      )}
    >
      <ResourceLink
        resource={resource}
        className={cn(
          "flex min-w-0 flex-1 items-center gap-1.5 overflow-hidden",
          variant === "thumbnail" && "w-full flex-col gap-0.5",
          gallery && "max-w-full flex-col gap-1 no-underline",
        )}
        onOpen={onPreview}
      >
        {sessionId && file && visual ? (
          <FileThumbnail
            sessionId={sessionId}
            file={file}
            className={cn("rounded-sm", gallery ? "size-16" : "size-8")}
          />
        ) : (
          <span
            className={cn(
              "flex shrink-0 items-center justify-center text-muted-foreground",
              gallery ? "size-16 bg-muted" : variant === "thumbnail" && "size-6",
            )}
          >
            <ResourceIcon kind={resource.kind} />
          </span>
        )}
        <span
          className={cn(
            "min-w-0 truncate",
            variant === "thumbnail" &&
              (visual
                ? "sr-only"
                : "line-clamp-2 w-full whitespace-normal break-words text-center text-[10px] leading-3"),
            gallery && "max-w-full text-[11px]",
          )}
        >
          {resource.name}
          {resource.kind !== "file" && variant !== "thumbnail" && (
            <span className="ml-1.5 text-[10px] text-muted-foreground">
              {resource.kind}
              {resource.count !== undefined ? ` · ${resource.count} cards` : ""}
            </span>
          )}
        </span>
      </ResourceLink>
      <Button
        type="button"
        variant="ghost"
        size="icon-sm"
        className={cn(
          "size-6 shrink-0",
          (gallery || variant === "thumbnail") && "absolute right-0 top-0 bg-background/95",
        )}
        aria-label={`Remove ${resource.name}`}
        onClick={() => onRemove?.(id)}
      >
        <X className="size-3" />
      </Button>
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
  const files = [
    ...uploaded.map(({ id, file }) => ({ id, resource: fileResource(file) })),
    ...resources,
  ];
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
      const countWidth = hiddenCount ? count.getBoundingClientRect().width : 0;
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
  }, [files.length, hiddenCount]);
  useEffect(() => {
    if (!overflow) setOpen(false);
  }, [overflow]);
  if (!files.length) return null;
  return (
    <div ref={container} className="relative mb-2 flex w-full min-w-0 items-center gap-2">
      <div aria-hidden="true" inert className="invisible absolute flex items-center gap-2">
        <span ref={thumbnailSize} className="w-16 shrink-0" />
        <span
          ref={countSize}
          className={cn(buttonVariants({ variant: "outline", size: "sm" }), COUNT_CLASS)}
        >
          +{hiddenCount || 1}
        </span>
      </div>
      <ul
        aria-label="Attached files"
        hidden={!visibleCount}
        className={cn("flex min-w-0 gap-2", !visibleCount && "hidden")}
      >
        {files.slice(0, visibleCount).map((attachment) => (
          <Attachment
            key={attachment.id}
            attachment={attachment}
            sessionId={sessionId}
            variant={files.length === 1 ? "chip" : "thumbnail"}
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
              size="sm"
              className={COUNT_CLASS}
              aria-label={`View all ${files.length} attachments`}
            >
              +{hiddenCount}
            </Button>
          </Popover.Trigger>
          <Popover.Portal>
            <Popover.Content
              aria-label="All attachments"
              side="top"
              align="end"
              sideOffset={8}
              collisionPadding={12}
              className="z-50 flex max-h-[min(24rem,var(--radix-popover-content-available-height))] w-[min(25rem,calc(100vw-1.5rem))] max-w-[var(--radix-popover-content-available-width)] flex-col overflow-hidden rounded-xl border border-border bg-popover text-foreground"
            >
              <div className="flex shrink-0 items-center justify-between gap-2 border-b border-border px-3 py-2 text-xs">
                <span>{files.length} attachments</span>
                <Popover.Close asChild>
                  <Button variant="ghost" size="icon-sm" aria-label="Close attachments">
                    <X />
                  </Button>
                </Popover.Close>
              </div>
              <ul
                aria-label="All attached files"
                className="grid min-h-0 grid-cols-3 gap-2 overflow-auto overscroll-contain p-3"
              >
                {files.map((attachment) => (
                  <Attachment
                    key={attachment.id}
                    attachment={attachment}
                    sessionId={sessionId}
                    variant="gallery"
                    onRemove={onRemove}
                    onPreview={() => setOpen(false)}
                  />
                ))}
              </ul>
            </Popover.Content>
          </Popover.Portal>
        </Popover.Root>
      )}
    </div>
  );
}
