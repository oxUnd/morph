import { defaultRangeExtractor, useVirtualizer } from "@tanstack/react-virtual";
import { ChevronRight, File, Folder } from "lucide-react";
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

export function FileList({
  sessionId,
  entries,
  layout,
  onSelect,
  onDirectory,
  children,
}: {
  sessionId: string;
  entries: ManagedFile[];
  layout: "list" | "thumbnails";
  onSelect: (file: FileReference) => void;
  onDirectory: (path: string) => void;
  children?: ReactNode;
}) {
  const t = useMessages();

  const rowId = useId();
  const viewport = useRef<HTMLDivElement>(null);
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
  const estimateSize = useCallback(() => (layout === "thumbnails" ? 112 : 80), [layout]);
  const virtual = useVirtualizer<HTMLDivElement, HTMLLIElement>({
    count: entries.length,
    getScrollElement: () => viewport.current,
    estimateSize,
    getItemKey,
    overscan: 4,
    rangeExtractor,
  });
  // biome-ignore lint/correctness/useExhaustiveDependencies: layout changes invalidate measured row heights
  useEffect(() => {
    virtual.measure();
  }, [virtual, layout]);
  useEffect(() => {
    if (pendingFocus === null) return;
    viewport.current
      ?.querySelector<HTMLButtonElement>(`[data-file-index="${pendingFocus}"]`)
      ?.focus({ preventScroll: true });
    setPendingFocus(null);
  }, [pendingFocus]);
  function navigate(event: KeyboardEvent<HTMLButtonElement>, index: number) {
    const next =
      event.key === "ArrowDown"
        ? Math.min(entries.length - 1, index + 1)
        : event.key === "ArrowUp"
          ? Math.max(0, index - 1)
          : event.key === "Home"
            ? 0
            : event.key === "End"
              ? entries.length - 1
              : null;
    if (next === null) return;
    event.preventDefault();
    const file = entries[next];
    if (!file) return;
    setFocusedKey(`${file.root}:${file.path}`);
    setPendingFocus(next);
    virtual.scrollToIndex(next, { align: "auto" });
  }
  return (
    <div
      ref={viewport}
      data-file-viewport
      data-file-count={entries.length}
      className="@container min-h-0 flex-1 overflow-y-auto p-2"
    >
      <ul
        aria-label={t("common.files")}
        className="relative m-0 w-full list-none p-0"
        style={{ height: virtual.getTotalSize(), overflowAnchor: "none" }}
      >
        {virtual.getVirtualItems().map((row) => {
          const entry = entries[row.index];
          if (!entry) return null;
          const identity = `${entry.root}:${entry.path}`;
          return (
            <li
              key={row.key}
              data-index={row.index}
              ref={virtual.measureElement}
              aria-posinset={row.index + 1}
              aria-setsize={entries.length}
              className="absolute left-0 top-0 w-full"
              style={{ transform: `translateY(${row.start}px)` }}
            >
              <button
                type="button"
                data-file-row
                data-file-index={row.index}
                aria-label={entry.name}
                aria-describedby={`${rowId}-${encodeURIComponent(identity)}`}
                title={`${entry.root}/${entry.path}`}
                onFocus={() => setFocusedKey(identity)}
                onBlur={(event) => {
                  if (!viewport.current?.contains(event.relatedTarget)) setFocusedKey(null);
                }}
                onKeyDown={(event) => navigate(event, row.index)}
                className="grid w-full grid-cols-[minmax(0,1fr)_4rem] items-center gap-x-3 gap-y-1 rounded px-3 py-2.5 text-left text-sm hover:bg-muted focus-visible:outline-2 focus-visible:outline-ring @min-[520px]:grid-cols-[minmax(0,1fr)_auto_4rem]"
                onClick={() =>
                  entry.type === "directory" ? onDirectory(entry.path) : onSelect(entry)
                }
              >
                <span className="col-start-1 row-start-1 flex min-w-0 items-center gap-3">
                  {layout === "thumbnails" ? (
                    <FileThumbnail sessionId={sessionId} file={entry} />
                  ) : entry.type === "directory" ? (
                    <Folder className="size-4 shrink-0 text-muted-foreground" />
                  ) : (
                    <File className="size-4 shrink-0 text-muted-foreground" />
                  )}
                  <span className="min-w-0 break-all">{entry.name}</span>
                </span>
                <FileTimestamps
                  id={`${rowId}-${encodeURIComponent(identity)}`}
                  file={entry}
                  className={cn(layout === "thumbnails" && "pl-[68px]")}
                />
                <span className="col-start-2 row-start-1 justify-self-end text-xs tabular-nums text-muted-foreground @min-[520px]:col-start-3">
                  {entry.type === "file" ? (
                    formatBytes(entry.size_bytes)
                  ) : (
                    <ChevronRight className="size-3.5" />
                  )}
                </span>
              </button>
            </li>
          );
        })}
      </ul>
      {children}
    </div>
  );
}
