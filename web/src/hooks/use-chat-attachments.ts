import { useEffect, useRef, useState } from "react";
import { errorMessage } from "@/lib/api";
import { mediaKind, type VideoClip } from "@/lib/media-selection";
import { AttachmentUploadError } from "@/lib/message-files";
import { useFileDrop } from "./use-file-drop";

interface PendingMedia {
  id: string;
  file: File;
}

export function useChatAttachments({
  sessionId,
  disabled,
  onUpload,
}: {
  sessionId: string;
  disabled: boolean;
  onUpload: (files: File[], clip?: VideoClip) => Promise<void>;
}) {
  const [media, setMedia] = useState<PendingMedia[]>([]);
  const [failure, setFailure] = useState<{ message: string; files: File[] } | null>(null);
  const owner = useRef({ sessionId, onUpload });
  const { dragging, handlers, reset } = useFileDrop({ disabled, onFiles: select, onError: failed });

  useEffect(() => {
    if (owner.current.sessionId === sessionId && owner.current.onUpload === onUpload) return;
    owner.current = { sessionId, onUpload };
    reset();
    setMedia([]);
    setFailure(null);
  }, [sessionId, onUpload, reset]);

  function failed(message: string, files: File[] = []) {
    setFailure((previous) => ({ message, files: [...(previous?.files ?? []), ...files] }));
  }

  async function uploadOriginals(files: File[]) {
    const target = owner.current;
    try {
      await onUpload(files);
    } catch (error) {
      if (target !== owner.current) return;
      failed(errorMessage(error), error instanceof AttachmentUploadError ? error.remaining : files);
    }
  }

  function select(files: File[]) {
    if (disabled) return;
    const originals: File[] = [];
    const previews: PendingMedia[] = [];
    for (const file of files) {
      if (mediaKind(file) === "file") originals.push(file);
      else previews.push({ id: crypto.randomUUID(), file });
    }
    if (originals.length) void uploadOriginals(originals);
    if (previews.length) setMedia((pending) => [...pending, ...previews]);
  }

  const current = media[0];
  return {
    dragging,
    handlers,
    picker: {
      onSelect: select,
      editor: current && {
        ...current,
        remaining: media.length,
        onUpload,
        // Another drop may append files while the current original uploads in the background.
        onClose: () => setMedia((pending) => (pending[0] === current ? pending.slice(1) : pending)),
        onAttachAll: () => {
          setMedia([]);
          void uploadOriginals(media.map(({ file }) => file));
        },
      },
    },
    failure,
    discard: () => setFailure(null),
    retry: () => {
      if (disabled || !failure?.files.length) return;
      setFailure(null);
      void uploadOriginals(failure.files);
    },
  };
}
