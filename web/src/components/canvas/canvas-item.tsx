import {
  FileText,
  Image as ImageIcon,
  Layers,
  Music2,
  Sparkles,
  StickyNote,
  Video,
} from "lucide-react";
import { type KeyboardEvent, type PointerEvent, useEffect, useRef } from "react";
import type { CanvasItem as Item } from "@/lib/canvas";
import { CanvasCard } from "./canvas-card";
import { CanvasFile } from "./canvas-file";

export function CanvasItemView({
  sessionId,
  item,
  selected,
  editing,
  onPointerDown,
  onResize,
  onKeyDown,
  onEdit,
  onText,
  readonly = false,
}: {
  sessionId: string;
  item: Item;
  selected: boolean;
  editing: boolean;
  onPointerDown: (event: PointerEvent) => void;
  onResize: (event: PointerEvent) => void;
  onKeyDown: (event: KeyboardEvent) => void;
  onEdit: (editing: boolean) => void;
  onText: (text: string) => void;
  readonly?: boolean;
}) {
  const name =
    item.kind === "note"
      ? "Note"
      : item.kind === "file"
        ? item.file.name
        : item.kind === "frame"
          ? item.title
          : `${item.modality} generation`;
  const textarea = useRef<HTMLTextAreaElement>(null);
  useEffect(() => {
    if (editing) textarea.current?.focus();
  }, [editing]);
  const icon =
    item.kind === "note"
      ? StickyNote
      : item.kind === "frame"
        ? Layers
        : item.kind === "generation"
          ? Sparkles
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
            : `Canvas ${item.kind}: ${name}`
      }
      title={name}
      selectionLabel={`Select ${item.kind === "note" ? "note" : name}`}
      icon={icon}
      rect={item}
      selected={selected}
      locked={item.locked}
      frame={item.kind === "frame"}
      movable={!readonly && !item.locked}
      resizable={selected && !editing && !readonly && !item.locked}
      onPointerDown={onPointerDown}
      onKeyDown={onKeyDown}
      onDoubleClick={() => !readonly && !item.locked && item.kind === "note" && onEdit(true)}
      onResize={onResize}
    >
      {item.kind === "note" ? (
        editing ? (
          <textarea
            ref={textarea}
            aria-label="Edit canvas note"
            value={item.text}
            maxLength={20_000}
            className="min-h-0 w-full flex-1 resize-none rounded-b-lg bg-primary/5 p-4 text-sm outline-none"
            onChange={(event) => onText(event.target.value)}
            onBlur={() => onEdit(false)}
            onKeyDown={(event) => {
              event.stopPropagation();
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
            aria-label="Edit note"
            className="min-h-0 flex-1 overflow-y-auto whitespace-pre-wrap break-words rounded-b-lg bg-primary/5 p-4 text-left text-sm outline-none focus-visible:ring-2 focus-visible:ring-ring"
            onDoubleClick={() => !readonly && !item.locked && onEdit(true)}
            onClick={() => !readonly && !item.locked && onEdit(true)}
          >
            {item.text || (
              <span className="text-muted-foreground">
                Write a brief, collect an idea, or leave a direction…
              </span>
            )}
          </button>
        )
      ) : item.kind === "file" ? (
        <CanvasFile sessionId={sessionId} item={item} />
      ) : item.kind === "generation" ? (
        <div className="min-h-0 flex-1 overflow-y-auto p-4 text-xs">
          <span className="mb-3 inline-block rounded bg-primary/10 px-2 py-1 text-primary">
            {item.status ?? "idle"}
          </span>
          <p className="whitespace-pre-wrap break-words">
            {item.prompt || "Select this node to configure its prompt and inputs."}
          </p>
          {item.error && <p className="mt-2 text-destructive">{item.error}</p>}
          {item.output_text && (
            <p className="mt-3 whitespace-pre-wrap border-t border-border pt-3 text-muted-foreground">
              {item.output_text.slice(0, 1500)}
            </p>
          )}
        </div>
      ) : (
        <button
          type="button"
          aria-label={`Select frame ${item.title}`}
          className="min-h-0 flex-1"
          onPointerDown={onPointerDown}
        />
      )}
    </CanvasCard>
  );
}
