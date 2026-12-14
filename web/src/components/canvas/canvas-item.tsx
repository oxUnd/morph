import { FileText, Image as ImageIcon, Layers, Music2, StickyNote, Video } from "lucide-react";
import { type KeyboardEvent, type PointerEvent, type ReactNode, useEffect, useRef } from "react";
import { Markdown } from "@/components/markdown";
import type { CanvasItem as Item } from "@/lib/canvas";
import type { CanvasStore } from "@/lib/canvas-store";
import { taskOf } from "@/lib/canvas-tasks";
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
  onEdit,
  onText,
  onReference,
  readonly = false,
  autoHeight = false,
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
  onEdit: (editing: boolean) => void;
  onText: (text: string) => void;
  onReference: (id: string) => void;
  readonly?: boolean;
  autoHeight?: boolean;
  onMeasure?: (size: { width: number; height: number }) => void;
}) {
  const name =
    item.title ||
    (item.kind === "note"
      ? "Note"
      : item.kind === "file"
        ? item.file.name
        : item.kind === "frame"
          ? item.title
          : `${item.modality} generation`);
  const textarea = useRef<HTMLTextAreaElement>(null);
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
                : FileText;
  return (
    <CanvasCard
      id={item.id}
      label={
        item.kind === "note"
          ? "Canvas note"
          : item.kind === "file"
            ? `Canvas file: ${item.file.name}`
            : `Canvas ${task ? "task" : item.kind}: ${name}`
      }
      title={name}
      selectionLabel={`Select ${item.kind === "note" ? item.title || "note" : name}`}
      icon={icon}
      generation={item.kind === "generation"}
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
            aria-label="Edit canvas note"
            value={item.text}
            maxLength={20_000}
            className="min-h-0 w-full flex-1 resize-none rounded-b-lg bg-primary/5 p-3 text-[11px] leading-4 outline-none"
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
            aria-label={readonly || item.locked ? "Read-only note" : "Edit note"}
            aria-disabled={readonly || item.locked}
            className="min-h-0 flex-1 overflow-y-auto break-words rounded-b-lg bg-primary/5 p-3 text-left text-[11px] leading-4 outline-none focus-visible:ring-2 focus-visible:ring-ring"
            onDoubleClick={() => !readonly && !item.locked && onEdit(true)}
            onClick={() => !readonly && !item.locked && onEdit(true)}
          >
            {item.text ? (
              <Markdown className="canvas-markdown" content={item.text} interactive={false} />
            ) : (
              <span className="text-muted-foreground">
                {readonly || item.locked
                  ? "Empty note"
                  : "Write a brief, collect an idea, or leave a direction…"}
              </span>
            )}
          </button>
        )
      ) : item.kind === "file" ? (
        <CanvasFile sessionId={sessionId} item={item} fitContent={autoHeight} />
      ) : item.kind === "generation" ? (
        <CanvasGeneration
          store={store}
          node={item}
          selected={selected}
          fitContent={autoHeight}
          onReference={onReference}
        />
      ) : (
        <button
          type="button"
          aria-label={`Select frame ${item.title}`}
          className="min-h-0 flex-1"
          onPointerDown={onPointerDown}
        />
      )}
      {ports}
    </CanvasCard>
  );
}
