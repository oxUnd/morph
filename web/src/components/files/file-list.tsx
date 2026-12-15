import { defaultRangeExtractor, useVirtualizer } from "@tanstack/react-virtual";
import { ChevronRight, Ellipsis } from "lucide-react";
import {
  type KeyboardEvent,
  type ReactNode,
  useCallback,
  useEffect,
  useId,
  useMemo,
  useRef,
  useState,
} from "react";
import { useMessages } from "@/i18n";
import type { FileReference, ManagedFile } from "@/lib/files";
import { cn, formatBytes } from "@/lib/utils";
import { FileThumbnail } from "./file-thumbnail";
import { FileTimestamps } from "./file-timestamps";
import { useFileDrag } from "./use-file-drag";
import type { FileOperations } from "./use-file-operations";

export function FileList({
  sessionId,
  entries,
  layout,
  onSelect,
  onDirectory,
  children,
  op,
}: {
  sessionId: string;
  entries: ManagedFile[];
  layout: "list" | "thumbnails" | "grid";
  op?: FileOperations;
  onSelect: (file: FileReference) => void;
  onDirectory: (path: string) => void;
  children?: ReactNode;
}) {
  const t = useMessages();

  const rowId = useId();
  const viewport = useRef<HTMLFieldSetElement>(null);
  const [focusedKey, setFocusedKey] = useState<string | null>(null);
  const [pendingFocus, setPendingFocus] = useState<number | null>(null);
  const focusedIndex = useMemo(
    () =>
      focusedKey === null
        ? -1
        : entries.findIndex((file) => `${file.root}:${file.path}` === focusedKey),
    [entries, focusedKey],
  );
  const rangeExtractor = useCallback(
    (range: Parameters<typeof defaultRangeExtractor>[0]) => {
      const indices = defaultRangeExtractor(range);
      if (focusedIndex >= 0 && !indices.includes(focusedIndex)) indices.push(focusedIndex);
      return indices.sort((left, right) => left - right);
    },
    [focusedIndex],
  );
  const getItemKey = useCallback(
    (index: number) => `${entries[index]?.root}:${entries[index]?.path}`,
    [entries],
  );
  const grid = layout === "grid";
  const [width, setWidth] = useState(0);
  useEffect(() => {
    const list = viewport.current;
    if (!list) return;
    const resize = () => setWidth(list.clientWidth);
    resize();
    if (typeof ResizeObserver === "undefined") return;
    const observer = new ResizeObserver(resize);
    observer.observe(list);
    return () => observer.disconnect();
  }, []);
  // The grid uses 108px minimum tracks, 8px gutters and 9px side insets.
  const columns = grid ? (width <= 360 ? 3 : Math.floor((width - 10) / 116)) : 1;
  const cellWidth = (width - 18 - 8 * (columns - 1)) / columns;
  const gap = grid ? 14 : 0;
  const rowHeight = grid
    ? Math.ceil(Math.max(0, cellWidth) + 25.5)
    : layout === "thumbnails"
      ? 72
      : 36;
  const drag = useFileDrag(op, entries, columns, rowHeight, gap);
  const estimateSize = useCallback(() => rowHeight, [rowHeight]);
  function open(file: ManagedFile) {
    if (file.type === "directory") onDirectory(file.path);
    else onSelect(file);
  }
  const virtual = useVirtualizer<HTMLFieldSetElement, HTMLLIElement>({
    count: entries.length,
    lanes: columns,
    gap,
    getScrollElement: () => viewport.current,
    estimateSize,
    getItemKey,
    overscan: 4,
    rangeExtractor,
  });
  // biome-ignore lint/correctness/useExhaustiveDependencies: layout changes invalidate measured row heights
  useEffect(() => {
    virtual.measure();
  }, [virtual, layout, columns, rowHeight]);
  useEffect(() => {
    if (pendingFocus === null) return;
    viewport.current
      ?.querySelector<HTMLButtonElement>(`[data-file-index="${pendingFocus}"]`)
      ?.focus({ preventScroll: true });
    setPendingFocus(null);
  }, [pendingFocus]);
  function navigate(event: KeyboardEvent<HTMLButtonElement>, index: number) {
    const active = entries[index];
    if (op && active && (event.key === "Enter" || event.key === " ")) {
      event.preventDefault();
      if (event.metaKey || event.ctrlKey) op.choose(active, false, true);
      else open(active);
      return;
    }
    if ((event.ctrlKey || event.metaKey) && event.key === "ArrowUp") return;
    const next =
      event.key === "ArrowLeft"
        ? Math.max(0, index - 1)
        : event.key === "ArrowRight"
          ? Math.min(entries.length - 1, index + 1)
          : event.key === "ArrowDown"
            ? Math.min(entries.length - 1, index + columns)
            : event.key === "ArrowUp"
              ? Math.max(0, index - columns)
              : event.key === "Home"
                ? 0
                : event.key === "End"
                  ? entries.length - 1
                  : null;
    if (next === null) return;
    event.preventDefault();
    const file = entries[next];
    if (!file) return;
    op?.choose(file, event.shiftKey);
    setFocusedKey(`${file.root}:${file.path}`);
    setPendingFocus(next);
    virtual.scrollToIndex(next, { align: "auto" });
  }
  return (
    <fieldset
      tabIndex={-1}
      aria-label={t("common.files")}
      ref={viewport}
      onPointerDown={drag.start}
      onDragStart={(event) => event.preventDefault()}
      onContextMenu={(event) => {
        if (op && !event.defaultPrevented) {
          event.preventDefault();
          op.setMenu({ kind: "paste", x: event.clientX + 245, y: event.clientY });
        }
      }}
      data-file-viewport
      data-file-count={entries.length}
      data-layout={layout}
      className="fm-list min-h-0 min-w-0 flex-1 select-none overflow-y-auto overscroll-contain"
    >
      <ul
        aria-label={t("common.files")}
        className="relative m-0 w-full list-none p-0"
        style={{ height: virtual.getTotalSize(), overflowAnchor: "none" }}
      >
        {virtual.getVirtualItems().map((row) => {
          const entry = entries[row.index];
          if (!entry) return null;
          const tags = op?.labels.get(entry.file_id ?? "") ?? [];
          const identity = getItemKey(row.index);
          const selected = op?.keys.has(identity);
          // Neighbors may be outside the virtual window.
          const join = !grid && selected;
          return (
            <li
              key={row.key}
              data-index={row.index}
              aria-posinset={row.index + 1}
              aria-setsize={entries.length}
              className="fm-item absolute left-0 top-0 w-full"
              data-selected={selected}
              data-join-before={
                (join && row.index > 0 && op?.keys.has(getItemKey(row.index - 1))) || undefined
              }
              data-join-after={
                (join &&
                  row.index + 1 < entries.length &&
                  op?.keys.has(getItemKey(row.index + 1))) ||
                undefined
              }
              style={{
                width: grid ? cellWidth : "100%",
                left: row.lane * (cellWidth + 8),
                height: rowHeight,
                transform: `translateY(${row.start}px)`,
              }}
            >
              <button
                type="button"
                data-file-row
                data-file-index={row.index}
                aria-label={entry.name}
                aria-describedby={`${rowId}-${encodeURIComponent(identity)}`}
                title={[
                  `${entry.root}/${entry.path}`,
                  entry.created_at &&
                    `${t("common.created")} ${new Date(entry.created_at * 1000).toLocaleString()}`,
                  entry.modified_at &&
                    `${t("common.modified")} ${new Date(entry.modified_at * 1000).toLocaleString()}`,
                  ...tags.map((tag) => tag.name),
                ]
                  .filter(Boolean)
                  .join("\n")}
                onFocus={() => setFocusedKey(identity)}
                onBlur={(event) => {
                  if (!viewport.current?.contains(event.relatedTarget)) setFocusedKey(null);
                }}
                onKeyDown={(event) => navigate(event, row.index)}
                data-drop={
                  entry.type === "directory"
                    ? JSON.stringify({ root: entry.root, path: entry.path })
                    : undefined
                }
                aria-pressed={selected}
                className={cn("fm-open", op?.cut.has(identity) && "opacity-45")}
                onContextMenu={(event) => {
                  if (op) {
                    event.preventDefault();
                    op.openMenu("actions", event.currentTarget, entry, event);
                  }
                }}
                onDoubleClick={() => {
                  if (op && !op.multi) open(entry);
                }}
                onClick={(event) => {
                  if (event.detail && drag.ignore.current) return;
                  if (op && (event.shiftKey || event.ctrlKey || event.metaKey || op.multi))
                    op.choose(entry, event.shiftKey, event.ctrlKey || event.metaKey || op.multi);
                  else if (!op || !event.detail || window.matchMedia("(pointer:coarse)").matches)
                    open(entry);
                  else op.choose(entry);
                }}
              >
                <span data-handle className="fm-thumb">
                  <FileThumbnail
                    sessionId={sessionId}
                    file={entry}
                    managerLayout={layout}
                    className="size-full rounded-none bg-transparent"
                  />
                </span>
                <span className="fm-desc">
                  <span data-handle className="fm-name">
                    {entry.name}
                  </span>
                  <FileTimestamps
                    id={`${rowId}-${encodeURIComponent(identity)}`}
                    file={entry}
                    className={layout === "thumbnails" ? undefined : "sr-only"}
                  />
                </span>
                {!grid && (
                  <span className="fm-size">
                    {entry.type === "file" ? formatBytes(entry.size_bytes) : <ChevronRight />}
                  </span>
                )}
              </button>
              {op && (
                <button
                  type="button"
                  aria-label={`${t("manager.menu")} · ${entry.name}`}
                  title={tags.map((tag) => tag.name).join(", ") || t("manager.menu")}
                  className="fm-mark"
                  onContextMenu={(e) => {
                    e.preventDefault();
                    op.openMenu("actions", e.currentTarget, entry, e);
                  }}
                  onClick={(e) => op.openMenu("actions", e.currentTarget, entry)}
                >
                  {!!tags.length && (
                    <span className="fm-dots">
                      {tags.slice(0, 3).map((tag) => (
                        <span key={tag.name} title={tag.name} style={{ background: tag.color }} />
                      ))}
                    </span>
                  )}
                  <Ellipsis />
                </button>
              )}
            </li>
          );
        })}
      </ul>
      {children}
    </fieldset>
  );
}
