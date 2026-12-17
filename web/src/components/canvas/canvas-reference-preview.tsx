import { Maximize2, Minimize2, Type } from "lucide-react";
import { FileHoverPreview, isVisualFile } from "@/components/files/file-hover-preview";
import { FileThumbnail } from "@/components/files/file-thumbnail";
import { Markdown } from "@/components/markdown";
import { Button } from "@/components/ui/button";
import { HoverPreview } from "@/components/ui/hover-preview";
import { useMessages } from "@/i18n";
import type { CanvasDocument, CanvasItem } from "@/lib/canvas";
import { canvasReferenceLabel, currentVersion, versionFile } from "@/lib/canvas-creative";
import { cn } from "@/lib/utils";
import { itemIcon } from "./canvas-input-menu";
import type { CanvasInputHandle } from "./use-canvas-input-order";

export function CanvasReferencePreview({
  source,
  document,
  sessionId,
  onReference,
  reorder,
}: {
  source: CanvasItem;
  document: CanvasDocument;
  sessionId?: string;
  onReference: (id: string) => void;
  reorder?: CanvasInputHandle;
}) {
  const t = useMessages();
  const label = canvasReferenceLabel(source);
  const Icon = itemIcon(source);
  const version = source.kind === "generation" ? currentVersion(document, source) : undefined;
  const file = source.kind === "file" ? source.file : versionFile(document, version)?.file;
  const visual = sessionId && file && isVisualFile(file);
  const result = source.kind === "note" ? source.text : version?.text;
  const prompt =
    !result?.trim() && source.kind === "generation" && !file ? source.prompt : undefined;
  const text = prompt ?? result;
  const link = (
    <button
      type="button"
      {...reorder}
      aria-description={reorder && t("canvas.dragOrUseArrowKeysToReorder")}
      aria-label={t("canvas.goToCard", { 0: label })}
      title={visual || text?.trim() ? undefined : label}
      className={cn(
        "grid size-12 place-items-center overflow-hidden rounded-xl bg-muted text-muted-foreground hover:ring-2 hover:ring-ring",
        reorder &&
          "cursor-grab active:cursor-grabbing [@media(pointer:coarse)]:size-18 [&>*]:pointer-events-none",
      )}
      onClick={() => onReference(source.id)}
    >
      {sessionId && file ? (
        <FileThumbnail
          sessionId={sessionId}
          file={file}
          className="size-full rounded-none [&_img]:object-cover"
        />
      ) : (
        <Icon className="size-5" />
      )}
    </button>
  );
  if (visual && sessionId && file)
    return (
      <FileHoverPreview sessionId={sessionId} reference={file} className="rounded-xl">
        {link}
      </FileHoverPreview>
    );
  if (!text?.trim()) return link;
  return (
    <HoverPreview
      className="rounded-xl"
      label={t("common.preview", { 0: label })}
      preview={({ expanded, enlarge }) => (
        <div
          className={cn(
            "flex min-h-0 max-w-[calc(100vw-32px)] flex-col",
            expanded ? "w-[min(42rem,88vw)] max-h-[80dvh]" : "w-80 max-h-[min(22rem,54dvh)]",
          )}
        >
          <div className="flex shrink-0 items-center gap-2 border-b border-border py-1 pl-2.5 pr-1">
            <Type className="size-4 shrink-0 text-primary" aria-hidden />
            <span className="min-w-0 flex-1 truncate text-sm font-medium">{label}</span>
            {prompt && (
              <span className="text-caption text-muted-foreground">{t("common.prompt")}</span>
            )}
            <Button
              type="button"
              variant="ghost"
              size="icon-sm"
              aria-label={
                expanded ? t("common.collapse") : t("common.expandWithValue", { 0: label })
              }
              onClick={() => enlarge(!expanded)}
            >
              {expanded ? <Minimize2 /> : <Maximize2 />}
            </Button>
          </div>
          <Markdown
            content={text}
            interactive={false}
            className={cn(
              "canvas-markdown min-h-0 overflow-auto overscroll-contain [&_p]:whitespace-pre-line",
              expanded ? "p-5 text-base! leading-7!" : "px-3 py-2.5 text-sm! leading-6!",
            )}
          />
        </div>
      )}
    >
      {link}
    </HoverPreview>
  );
}
