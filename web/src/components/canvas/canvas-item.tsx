import {
  FileCode2,
  FileText,
  Image as ImageIcon,
  Layers,
  Music2,
  StickyNote,
  Video,
} from "lucide-react";
import { type KeyboardEvent, type PointerEvent, type ReactNode, useEffect, useRef } from "react";
import { Markdown } from "@/components/markdown";
import { useMessages, valueLabel } from "@/i18n";
import type { CanvasItem as Item } from "@/lib/canvas";
import type { CanvasStore } from "@/lib/canvas-store";
import { taskOf } from "@/lib/canvas-tasks";
import { isHtmlFile } from "@/lib/files";
import { CanvasCard } from "./canvas-card";
import { CanvasFile } from "./canvas-file";
import { CanvasGeneration } from "./canvas-generation";
import { outputIcons } from "./canvas-prompt";
import { taskIcons } from "./canvas-task-actions";
import { CanvasTextarea } from "./canvas-textarea";

export function CanvasItemView({
  sessionId,
  store,
  item,
  selected,
  ports,
  editing,
  onPointerDown,
  onResize,
  onKeyDown,
  onViewNote,
  onEdit,
  onText,
  readonly = false,
  autoHeight = false,
  editor,
  onMeasure,
}: {
  sessionId: string;
  store: CanvasStore;
  item: Item;
  selected: boolean;
  ports?: ReactNode;
  editing: boolean;
  onPointerDown: (event: PointerEvent) => void;
  onResize: (event: PointerEvent) => void;
  onKeyDown: (event: KeyboardEvent) => void;
  onViewNote: (trigger: HTMLButtonElement) => void;
  onEdit: (editing: boolean) => void;
  onText: (text: string) => void;
  readonly?: boolean;
  autoHeight?: boolean;
  editor?: { open: boolean; change: (id?: string) => void };
  onMeasure?: (size: { width: number; height: number }) => void;
}) {
  const t = useMessages();

  const name =
    item.title ||
    (item.kind === "note"
      ? t("common.note")
      : item.kind === "file"
        ? item.file.name
        : item.kind === "frame"
          ? item.title
          : t("canvas.generation", { 0: valueLabel(item.modality) }));
  const textarea = useRef<HTMLTextAreaElement>(null);
  const writeEmptyNote = item.kind === "note" && !item.text && !readonly && !item.locked;
  useEffect(() => {
    if (editing) textarea.current?.focus();
  }, [editing]);
  const task = taskOf(item);
  const icon = task
    ? taskIcons[task]
    : item.kind === "note"
      ? StickyNote
      : item.kind === "frame"
        ? Layers
        : item.kind === "generation"
          ? outputIcons[item.modality]
          : item.file.mime.startsWith("image/")
            ? ImageIcon
            : item.file.mime.startsWith("audio/")
              ? Music2
              : item.file.mime.startsWith("video/")
                ? Video
                : isHtmlFile(item.file)
                  ? FileCode2
                  : FileText;
  return (
    <CanvasCard
      id={item.id}
      label={
        item.kind === "note"
          ? t("common.canvasNote")
          : item.kind === "file"
            ? t("canvas.canvasFile", { 0: item.file.name })
            : t("canvas.canvas", { 0: valueLabel(task ? "task" : item.kind), 1: name })
      }
      title={name}
      selectionLabel={t("common.select", {
        0: item.kind === "note" ? item.title || valueLabel("note") : name,
      })}
      icon={icon}
      rect={item}
      autoHeight={autoHeight}
      onMeasure={onMeasure}
      selected={selected}
      locked={item.locked}
      frame={item.kind === "frame"}
      movable={!readonly && !item.locked}
      resizable={item.kind !== "frame" && selected && !editing && !readonly && !item.locked}
      onPointerDown={onPointerDown}
      onKeyDown={onKeyDown}
      onDoubleClick={() => !readonly && !item.locked && item.kind === "note" && onEdit(true)}
      onResize={onResize}
    >
      {item.kind === "note" ? (
        editing && !readonly && !item.locked ? (
          <CanvasTextarea
            inputRef={textarea}
            aria-label={t("canvas.editCanvasNote")}
            value={item.text}
            maxLength={20_000}
            variant="embedded"
            className="min-h-0 flex-1 rounded-b-lg bg-primary/5 p-3 text-caption leading-4"
            onText={onText}
            onBlur={() => onEdit(false)}
            onKeyDown={(event) => {
              event.stopPropagation();
              if (event.nativeEvent.isComposing) return;
              if (
                event.key === "Escape" ||
                (event.key === "Enter" && (event.metaKey || event.ctrlKey))
              )
                event.currentTarget.blur();
            }}
          />
        ) : (
          <button
            type="button"
            data-canvas-pan
            aria-label={writeEmptyNote ? t("common.editNote") : t("common.preview", { 0: name })}
            aria-haspopup={writeEmptyNote ? undefined : "dialog"}
            className="min-h-0 flex-1 overflow-y-auto break-words rounded-b-lg bg-primary/5 p-3 text-left text-caption leading-4"
            onClick={(event) => (writeEmptyNote ? onEdit(true) : onViewNote(event.currentTarget))}
            onKeyDown={(event) => {
              if (event.key === " ") event.stopPropagation();
            }}
          >
            {item.text ? (
              <Markdown className="canvas-markdown" content={item.text} interactive={false} />
            ) : (
              <span className="text-muted-foreground">
                {readonly || item.locked
                  ? t("common.emptyNote")
                  : t("canvas.writeABriefCollectAnIdeaOrLeave")}
              </span>
            )}
          </button>
        )
      ) : item.kind === "file" ? (
        <CanvasFile sessionId={sessionId} item={item} fitContent={autoHeight} inlineHtml />
      ) : item.kind === "generation" ? (
        <CanvasGeneration editor={editor} store={store} node={item} fitContent={autoHeight} />
      ) : (
        <button
          type="button"
          data-canvas-pan
          aria-label={t("canvas.selectFrame", { 0: item.title })}
          className="min-h-0 flex-1"
          onPointerDown={onPointerDown}
        />
      )}
      {ports}
    </CanvasCard>
  );
}
