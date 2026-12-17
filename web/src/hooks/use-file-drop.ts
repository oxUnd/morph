import { type DragEvent, useCallback, useEffect, useRef, useState } from "react";
import { msg } from "@/i18n";
import { errorMessage } from "@/lib/api";

function hasFiles(transfer: DataTransfer | null) {
  return (
    !!transfer &&
    (Array.from(transfer.types ?? []).includes("Files") ||
      Array.from(transfer.items ?? []).some((item) => item.kind === "file") ||
      transfer.files?.length > 0)
  );
}

function insideDialog(target: EventTarget | null) {
  return target instanceof Element && !!target.closest("dialog[open]");
}

function directoryItem(item: DataTransferItem) {
  const entry = item as DataTransferItem & { getAsEntry?: () => FileSystemEntry | null };
  return (entry.getAsEntry?.() ?? entry.webkitGetAsEntry?.())?.isDirectory;
}

export function useFileDrop({
  disabled,
  onFiles,
  onError,
}: {
  disabled: boolean;
  onFiles: (files: File[]) => void;
  onError: (message: string) => void;
}) {
  const [dragging, setDragging] = useState(false);
  const depth = useRef(0);
  const reset = useCallback(() => {
    depth.current = 0;
    setDragging(false);
  }, []);

  useEffect(() => {
    const outsideOver = (event: globalThis.DragEvent) => {
      if (hasFiles(event.dataTransfer) && !event.defaultPrevented) {
        event.preventDefault();
        if (event.dataTransfer) event.dataTransfer.dropEffect = "none";
      }
    };
    const outsideDrop = (event: globalThis.DragEvent) => {
      if (hasFiles(event.dataTransfer)) event.preventDefault();
      reset();
    };
    const onKeyDown = (event: KeyboardEvent) => {
      if (event.key === "Escape") reset();
    };
    window.addEventListener("dragover", outsideOver);
    window.addEventListener("drop", outsideDrop);
    window.addEventListener("dragend", reset);
    window.addEventListener("blur", reset);
    window.addEventListener("keydown", onKeyDown);
    return () => {
      window.removeEventListener("dragover", outsideOver);
      window.removeEventListener("drop", outsideDrop);
      window.removeEventListener("dragend", reset);
      window.removeEventListener("blur", reset);
      window.removeEventListener("keydown", onKeyDown);
    };
  }, [reset]);
  useEffect(() => {
    if (disabled) reset();
  }, [disabled, reset]);

  return {
    dragging,
    reset,
    handlers: {
      onDragEnter(event: DragEvent<HTMLElement>) {
        if (!depth.current && !hasFiles(event.dataTransfer)) return;
        event.preventDefault();
        if (disabled || insideDialog(event.target)) return;
        depth.current += 1;
        setDragging(true);
      },
      onDragOver(event: DragEvent<HTMLElement>) {
        if (!depth.current && !hasFiles(event.dataTransfer)) return;
        event.preventDefault();
        event.dataTransfer.dropEffect = disabled || insideDialog(event.target) ? "none" : "copy";
      },
      onDragLeave() {
        depth.current = Math.max(0, depth.current - 1);
        if (!depth.current) setDragging(false);
      },
      onDrop(event: DragEvent<HTMLElement>) {
        reset();
        if (!hasFiles(event.dataTransfer)) return;
        event.preventDefault();
        event.stopPropagation();
        if (disabled || insideDialog(event.target)) return;
        try {
          const items = Array.from(event.dataTransfer.items ?? []).filter(
            (item) => item.kind === "file",
          );
          if (items.some(directoryItem)) {
            onError(msg("common.foldersCannotBeAttachedDropIndividualFilesInstead"));
            return;
          }
          const files = Array.from(event.dataTransfer.files ?? []);
          const selected = files.length
            ? files
            : items.map((item) => item.getAsFile()).filter((file): file is File => file !== null);
          if (!selected.length) {
            onError(msg("common.noReadableFilesWereFoundTryChoosingThem"));
            return;
          }
          onFiles(selected);
        } catch (error) {
          onError(errorMessage(error));
        }
      },
    },
  };
}
