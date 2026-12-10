import { type DragEvent, useCallback, useEffect, useRef, useState } from "react";
import { errorMessage } from "@/lib/api";
import { AttachmentUploadError } from "@/lib/message-files";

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
  sessionId,
  disabled,
  onUpload,
}: {
  sessionId: string;
  disabled: boolean;
  onUpload: (files: File[]) => Promise<void>;
}) {
  const [dragging, setDragging] = useState(false);
  const [failure, setFailure] = useState<{ message: string; files: File[] } | null>(null);
  const depth = useRef(0);
  const mounted = useRef(true);
  const identity = useRef({ sessionId, onUpload });
  identity.current = { sessionId, onUpload };
  const reset = useCallback(() => {
    depth.current = 0;
    setDragging(false);
  }, []);

  useEffect(() => {
    mounted.current = true;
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
      mounted.current = false;
      window.removeEventListener("dragover", outsideOver);
      window.removeEventListener("drop", outsideDrop);
      window.removeEventListener("dragend", reset);
      window.removeEventListener("blur", reset);
      window.removeEventListener("keydown", onKeyDown);
    };
  }, [reset]);
  useEffect(() => {
    if (identity.current.sessionId !== sessionId || identity.current.onUpload !== onUpload) return;
    reset();
    setFailure(null);
  }, [sessionId, onUpload, reset]);
  useEffect(() => {
    if (disabled) reset();
  }, [disabled, reset]);

  function failed(message: string, files: File[]) {
    setFailure((previous) => ({ message, files: [...(previous?.files ?? []), ...files] }));
  }

  async function upload(files: File[]) {
    const target = identity.current;
    try {
      await onUpload(files);
    } catch (error) {
      if (
        !mounted.current ||
        identity.current.sessionId !== target.sessionId ||
        identity.current.onUpload !== target.onUpload
      )
        return;
      failed(errorMessage(error), error instanceof AttachmentUploadError ? error.remaining : files);
    }
  }

  return {
    dragging,
    failure,
    discard: () => setFailure(null),
    retry: () => {
      if (disabled || !failure?.files.length) return;
      const remaining = failure.files;
      setFailure(null);
      void upload(remaining);
    },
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
            failed("Folders cannot be attached. Drop individual files instead.", []);
            return;
          }
          const files = Array.from(event.dataTransfer.files ?? []);
          const selected = files.length
            ? files
            : items.map((item) => item.getAsFile()).filter((file): file is File => file !== null);
          if (!selected.length) {
            failed(
              "No readable files were found. Try choosing them with the attachment button.",
              [],
            );
            return;
          }
          void upload(selected);
        } catch (error) {
          failed(errorMessage(error), []);
        }
      },
    },
  };
}
