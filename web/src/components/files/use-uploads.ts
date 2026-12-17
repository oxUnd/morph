import { useContext, useRef, useState, useSyncExternalStore } from "react";
import { useMessages } from "@/i18n";
import { ApiError, api } from "@/lib/api";
import type { FileTarget, ManagerState } from "@/lib/files";
import { SessionStreamContext } from "@/lib/session-stream-context";
import { UploadCancelled, UploadQueue } from "@/lib/upload-queue";

export { commandId } from "@/lib/upload-queue";

export function useUploads(
  session: string,
  uploads: ManagerState["uploads"],
  notify: (message: string) => void,
  refresh: () => Promise<void>,
) {
  const t = useMessages();
  const streams = useContext(SessionStreamContext);
  const [queue] = useState(() => streams?.uploads ?? new UploadQueue());
  const jobs = useSyncExternalStore(queue.subscribe, queue.getSnapshot);
  const picker = useRef<HTMLInputElement>(null);
  const destination = useRef<FileTarget>({ root: "workspace", path: "" });
  const chosen = useRef<string | undefined>(undefined);
  function pick(to: FileTarget, id?: string) {
    destination.current = to;
    chosen.current = id;
    picker.current?.click();
  }
  function enqueue(files: FileList, to: FileTarget, id?: string) {
    for (const file of Array.from(files)) {
      const pending = id ? uploads[id] : undefined;
      if (
        id &&
        (!pending ||
          pending.root !== to.root ||
          pending.path !== to.path ||
          file.name !== pending.name ||
          file.size !== pending.size)
      ) {
        notify(t("manager.mismatch"));
        return;
      }
      void queue
        .enqueue(session, "files", file, to, id)
        .then(refresh)
        .catch((error: unknown) => {
          if (!(error instanceof UploadCancelled)) notify(t("manager.failed"));
        });
      if (id) break;
    }
  }
  async function cancel(id: string) {
    try {
      await api.uploadChunk(session, id, "cancel=1");
    } catch (e) {
      if (!(e instanceof ApiError && e.status === 404)) {
        notify(t("manager.failed"));
        return;
      }
    }
    await refresh();
  }
  return {
    jobs,
    enqueue,
    pick,
    picker,
    selected: (files: FileList) => enqueue(files, destination.current, chosen.current),
    cancel,
  };
}
