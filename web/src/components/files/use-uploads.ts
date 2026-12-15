import { useRef, useState } from "react";
import { useMessages } from "@/i18n";
import { ApiError, api } from "@/lib/api";
import type { FileTarget, ManagerState, UploadStatus } from "@/lib/files";

const chunk = 4 * 1024 * 1024;
export const commandId = () => crypto.randomUUID().replaceAll("-", "");
const digest = async (data: ArrayBuffer) =>
  Array.from(new Uint8Array(await crypto.subtle.digest("SHA-256", data)), (b) =>
    b.toString(16).padStart(2, "0"),
  ).join("");
type Upload = { id: string; file: File; to: FileTarget; offset: number; paused: boolean };
export function useUploads(
  session: string,
  uploads: ManagerState["uploads"],
  notify: (message: string) => void,
  refresh: () => Promise<void>,
) {
  const t = useMessages();
  const [current, setCurrent] = useState<Upload | null>(null);
  const controller = useRef<AbortController | null>(null);
  const queue = useRef<Upload[]>([]);
  const picker = useRef<HTMLInputElement>(null);
  const destination = useRef<FileTarget>({ root: "workspace", path: "" });
  const chosen = useRef<string | undefined>(undefined);
  function pick(to: FileTarget, id?: string) {
    destination.current = to;
    chosen.current = id;
    picker.current?.click();
  }
  async function drain() {
    if (controller.current) return;
    const owner = new AbortController();
    controller.current = owner;
    const signal = owner.signal;
    try {
      while (queue.current.length) {
        const item = queue.current[0];
        if (!item) break;
        const { id, file, to } = item;
        setCurrent({ ...item, paused: false });
        const spec = { root: to.root, path: to.path, name: file.name, size: file.size };
        let retries = 0;
        let verified = 0,
          prefix = "";
        for (;;) {
          signal.throwIfAborted();
          try {
            let status = await api.beginUpload(session, id, spec);
            if (status.done) break;
            if (status.offset < verified) {
              verified = 0;
              prefix = "";
            }
            while (verified < status.offset) {
              signal.throwIfAborted();
              const data = await file.slice(verified, verified + chunk).arrayBuffer();
              prefix = await digest(new TextEncoder().encode(prefix + (await digest(data))).buffer);
              verified += data.byteLength;
            }
            if (verified !== status.offset || prefix !== status.prefix) throw new Error("prefix");
            item.offset = status.offset;
            setCurrent({ ...item });
            while (item.offset < file.size) {
              signal.throwIfAborted();
              const data = await file.slice(item.offset, item.offset + chunk).arrayBuffer();
              const sha = await digest(data);
              status = await api.uploadChunk(
                session,
                id,
                `offset=${item.offset}&sha256=${sha}`,
                data,
                signal,
              );
              prefix = await digest(new TextEncoder().encode(prefix + sha).buffer);
              verified += data.byteLength;
              if (verified !== status.offset || prefix !== status.prefix) throw new Error("prefix");
              item.offset = status.offset;
              retries = 0;
              setCurrent({ ...item });
            }
            signal.throwIfAborted();
            await api.uploadChunk(session, id, "finish=1");
            break;
          } catch (e) {
            if (
              signal.aborted ||
              retries >= 3 ||
              (!(e instanceof TypeError) && !(e instanceof ApiError && e.status >= 500))
            )
              throw e;
            await new Promise((resolve) => setTimeout(resolve, 500 * 2 ** retries++));
          }
        }
        queue.current.shift();
        setCurrent(null);
        await refresh();
      }
    } catch (e) {
      const item = queue.current[0];
      if (item) setCurrent({ ...item, paused: true });
      if (!signal.aborted)
        notify(
          e instanceof ApiError && e.status === 409
            ? t("manager.busy")
            : e instanceof ApiError && e.status === 429
              ? t("manager.quota")
              : e instanceof Error && e.message === "prefix"
                ? t("manager.mismatch")
                : t("manager.failed"),
        );
    } finally {
      controller.current = null;
    }
  }
  function enqueue(files: FileList, to: FileTarget, id?: string) {
    for (const file of Array.from(files)) {
      const matches = (u: UploadStatus) =>
        u.root === to.root && u.path === to.path && file.name === u.name && file.size === u.size;
      const pending = id ? uploads[id] : undefined;
      if (id && (!pending || !matches(pending))) {
        notify(t("manager.mismatch"));
        return;
      }
      const key = id ?? commandId();
      if (!queue.current.some((item) => item.id === key))
        queue.current.push({ file, id: key, to, offset: 0, paused: false });
      if (id) break;
    }
    void drain();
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
    if (current?.id === id) {
      queue.current.shift();
      setCurrent(null);
    }
    await refresh();
    void drain();
  }
  return {
    current,
    enqueue,
    pick,
    picker,
    selected: (files: FileList) => enqueue(files, destination.current, chosen.current),
    pause: () => controller.current?.abort(),
    resume: drain,
    cancel,
  };
}
