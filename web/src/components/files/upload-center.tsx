import { useQueryClient } from "@tanstack/react-query";
import { ChevronDown, ChevronUp, CloudUpload, X } from "lucide-react";
import { useEffect, useEffectEvent, useRef, useState, useSyncExternalStore } from "react";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { useSessionStreams } from "@/hooks/use-session-stream";
import { useMessages } from "@/i18n";
import { api } from "@/lib/api";
import { useCanvas } from "@/lib/canvas-context";
import type { UploadStatus } from "@/lib/files";
import {
  savedUploads,
  type Transfer,
  UploadCancelled,
  type UploadOrigin,
} from "@/lib/upload-queue";
import { formatBytes } from "@/lib/utils";

export function useUploadRecovery(session: string, enabled: boolean) {
  const streams = useSessionStreams();
  const canvas = useCanvas();
  const client = useQueryClient();
  const restore = useEffectEvent(async (origin: UploadOrigin, id: string, status: UploadStatus) => {
    const stream = streams.get(session);
    try {
      const result = await streams.uploads.restore(session, id, origin, status);
      if (result.asset) {
        const file = result.asset;
        if (origin === "canvas") await canvas?.addFile(file);
        else stream.attach(file);
      }
      await client.invalidateQueries({ queryKey: ["session-files", session] });
    } catch (error) {
      if (!(error instanceof UploadCancelled)) streams.uploads.report(id, error);
    }
  });
  useEffect(() => {
    if (!enabled) return;
    const pending = savedUploads(session);
    if (!pending.size) return;
    const abort = new AbortController();
    void api
      .fileState(session, abort.signal)
      .then((state) => {
        if (abort.signal.aborted) return;
        for (const [id, origin] of pending) {
          if (streams.uploads.getSnapshot().some((job) => job.id === id)) continue;
          const status = state.uploads[id];
          if (status) void restore(origin, id, status);
          else streams.uploads.clearSaved(session, id);
        }
      })
      .catch(() => {
        /* Files can still recover server-side transfers after reconnect. */
      });
    return () => abort.abort();
  }, [enabled, session, streams]);
}

export function UploadCenter() {
  const t = useMessages();
  const client = useQueryClient();
  const { uploads } = useSessionStreams();
  const items = useSyncExternalStore(uploads.subscribe, uploads.getSnapshot);
  const [collapsed, setCollapsed] = useState(false);
  const picker = useRef<HTMLInputElement>(null);
  const selection = useRef("");
  const active = items.filter((item) => item.phase !== "complete");
  const total = items.reduce((sum, item) => sum + item.spec.size, 0);
  const sent = items.reduce((sum, item) => sum + item.offset, 0);
  const previous = useRef<readonly Transfer[]>([]);
  useEffect(() => {
    if (!items.length) setCollapsed(false);
    if (
      items.some(
        (item) =>
          item.phase === "complete" &&
          !previous.current.some((old) => old.id === item.id && old.phase === "complete"),
      ) ||
      items.length < previous.current.length
    ) {
      for (const key of ["file-state", "file-pages", "files", "session-files"])
        void client.invalidateQueries({ queryKey: [key] });
    }
    previous.current = items;
  }, [items, client]);
  if (!items.length) return null;
  const origins = {
    chat: t("manager.chatSource"),
    canvas: t("common.canvas"),
    files: t("common.fileManager"),
  };
  const phases = {
    sending: t("common.uploading"),
    queued: t("manager.queued"),
    paused: t("manager.paused"),
    finishing: t("manager.working"),
    complete: t("common.done"),
    cancelling: t("manager.cancelling"),
    reselect: t("manager.paused"),
  };
  return (
    <section
      aria-label={t("manager.transfers")}
      className="fixed bottom-24 right-4 z-50 w-[min(352px,calc(100vw-2rem))] overflow-hidden rounded-xl border border-border bg-popover text-popover-foreground shadow-xl"
    >
      <Input
        hidden
        type="file"
        ref={picker}
        onChange={(e) => {
          const file = e.target.files?.[0];
          if (file) uploads.resume(selection.current, file);
          e.target.value = "";
        }}
      />
      <button
        type="button"
        className="flex w-full items-center gap-2 px-3 py-2 text-xs hover:bg-muted"
        aria-expanded={!collapsed}
        onClick={() => setCollapsed(!collapsed)}
      >
        <CloudUpload className="size-4 text-primary" />
        <span className="font-medium">
          {t("manager.transfers")} · {active.length || t("common.done")}
        </span>
        <span className="ml-auto tabular-nums text-muted-foreground">
          {formatBytes(sent)} / {formatBytes(total)}
        </span>
        {collapsed ? <ChevronUp className="size-4" /> : <ChevronDown className="size-4" />}
      </button>
      {collapsed ? (
        <progress
          aria-label={t("manager.transfers")}
          className="block h-1 w-full appearance-none overflow-hidden rounded-full bg-muted [&::-moz-progress-bar]:bg-primary [&::-webkit-progress-bar]:bg-muted [&::-webkit-progress-value]:bg-primary"
          max={total || 1}
          value={sent}
        />
      ) : (
        <ul className="max-h-[min(45dvh,360px)] overflow-auto overscroll-contain">
          {items.map((job) => {
            const waiting = job.phase === "paused" || job.phase === "reselect";
            return (
              <li key={job.id} className="border-t border-border px-3 py-2 text-xs">
                <div className="flex items-center gap-2">
                  <span className="shrink-0 rounded bg-primary/10 px-1 text-caption text-primary">
                    {origins[job.origin]}
                  </span>
                  <span className="min-w-0 flex-1 truncate" title={job.spec.name}>
                    {job.spec.name}
                  </span>
                  <span className="tabular-nums">
                    {job.phase === "complete"
                      ? "100"
                      : Math.min(99, Math.floor((job.offset * 100) / (job.spec.size || 1)))}
                    %
                  </span>
                </div>
                <progress
                  aria-label={job.spec.name}
                  className="my-1.5 block h-1 w-full appearance-none overflow-hidden rounded-full bg-muted [&::-moz-progress-bar]:bg-primary [&::-webkit-progress-bar]:bg-muted [&::-webkit-progress-value]:bg-primary"
                  max={job.spec.size || 1}
                  value={job.offset}
                />
                <div className="flex flex-wrap items-center gap-1 text-caption">
                  <span className="mr-auto text-muted-foreground">
                    {phases[job.phase]} · {formatBytes(job.offset)} / {formatBytes(job.spec.size)}
                  </span>
                  {job.phase === "reselect" ? (
                    <Button
                      variant="ghost"
                      size="xs"
                      onClick={() => {
                        selection.current = job.id;
                        picker.current?.click();
                      }}
                    >
                      {t("manager.reselect")}
                    </Button>
                  ) : waiting ? (
                    <Button variant="ghost" size="xs" onClick={() => uploads.resume(job.id)}>
                      {t("manager.resume")}
                    </Button>
                  ) : (
                    (job.phase === "sending" || job.phase === "queued") && (
                      <Button variant="ghost" size="xs" onClick={() => uploads.pause(job.id)}>
                        {t("manager.pause")}
                      </Button>
                    )
                  )}
                  {job.phase === "complete" ? (
                    <Button
                      variant="ghost"
                      size="icon-xs"
                      aria-label={t("common.removeWithValue", { 0: job.spec.name })}
                      onClick={() => uploads.dismiss(job.id)}
                    >
                      <X />
                    </Button>
                  ) : (
                    !["finishing", "cancelling"].includes(job.phase) && (
                      <Button size="xs" variant="ghost" onClick={() => void uploads.cancel(job.id)}>
                        {t("manager.cancel")}
                      </Button>
                    )
                  )}
                </div>
                {job.error && (
                  <p role="alert" className="mt-1 break-words text-destructive">
                    {job.error}
                  </p>
                )}
              </li>
            );
          })}
        </ul>
      )}
    </section>
  );
}
