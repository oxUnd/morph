import { msg } from "@/i18n";
import { ApiError, api, errorMessage } from "./api";
import { getAuthSnapshot } from "./auth";
import type { FileTarget, ManagedFile, UploadSpec, UploadStatus } from "./files";
import { mediaKind } from "./media-selection";

export const chunkSize = 4 * 1024 * 1024;
export const rawUploadLimit = 64 * 1024 * 1024;
export const videoLimit = 64 * 1024 * 1024 * 1024;
export const commandId = () => crypto.randomUUID().replaceAll("-", "");
export const resumable = (file: File) => mediaKind(file) === "video" || file.size >= chunkSize;
export const assetLimit = (file: File) =>
  mediaKind(file) === "video" ? videoLimit : rawUploadLimit;

const digest = async (data: ArrayBuffer) =>
  Array.from(new Uint8Array(await crypto.subtle.digest("SHA-256", data)), (b) =>
    b.toString(16).padStart(2, "0"),
  ).join("");
const extend = (prefix: string, sha: string) =>
  digest(new TextEncoder().encode(prefix + sha).buffer);

export type UploadOrigin = "files" | "chat" | "canvas";
export type Transfer = {
  id: string;
  session: string;
  origin: UploadOrigin;
  spec: UploadSpec;
  offset: number;
  phase: "queued" | "sending" | "paused" | "finishing" | "complete" | "reselect" | "cancelling";
  error?: string;
};
type Published = UploadStatus & { asset?: ManagedFile };
type Job = Transfer & {
  started: boolean;
  receipt?: UploadStatus;
  file?: File;
  controller?: AbortController;
  resolve: (status: Published) => void;
  reject: (error: unknown) => void;
  verified: number;
  prefix: string;
};
export class UploadCancelled extends Error {
  constructor() {
    super(msg("manager.cancelled"));
  }
}

function failure(error: unknown) {
  if (error instanceof ApiError && error.status === 409) return msg("manager.busy");
  if (error instanceof ApiError && error.status === 429) return msg("manager.quota");
  return errorMessage(error);
}

function remember(job: Pick<Transfer, "id" | "session" | "origin">, remove = false) {
  // Remember routing only. The authenticated server owns the verified offset.
  try {
    const user = getAuthSnapshot().username;
    if (!user) return;
    const key = `morph.upload.${user}.${job.session}.${job.id}`;
    if (remove) localStorage.removeItem(key);
    else localStorage.setItem(key, job.origin);
  } catch {
    /* Storage may be unavailable. The Files panel can still recover the upload. */
  }
}

export function savedUploads(session: string) {
  const saved = new Map<string, UploadOrigin>();
  try {
    const user = getAuthSnapshot().username;
    if (!user) return saved;
    const prefix = `morph.upload.${user}.${session}.`;
    for (const key of Object.keys(localStorage)) {
      if (!key.startsWith(prefix)) continue;
      const id = key.slice(prefix.length);
      const source = localStorage.getItem(key);
      if (
        /^[a-f0-9]{32}$/.test(id) &&
        (source === "chat" || source === "canvas" || source === "files")
      )
        saved.set(id, source);
    }
  } catch {
    /* Private browsing can disable local storage. */
  }
  return saved;
}

export class UploadQueue {
  private jobs = new Map<string, Job>();
  private listeners = new Set<() => void>();
  private snapshot: Transfer[] = [];
  private active = false;
  private disposed = false;
  private timers = new Set<ReturnType<typeof setTimeout>>();
  subscribe = (callback: () => void) => {
    this.listeners.add(callback);
    return () => this.listeners.delete(callback);
  };
  getSnapshot = () => this.snapshot;
  private emit() {
    this.snapshot = Array.from(
      this.jobs.values(),
      ({ id, session, origin, spec, phase, offset, error }) => ({
        id,
        session,
        origin,
        spec,
        phase,
        offset,
        error,
      }),
    );
    for (const listener of this.listeners) listener();
  }

  private add(item: Transfer, file?: File) {
    return new Promise<Published>((resolve, reject) => {
      if (this.disposed || this.jobs.has(item.id)) return reject(new UploadCancelled());
      const job: Job = {
        ...item,
        file,
        resolve,
        reject,
        started: item.phase === "reselect",
        verified: 0,
        prefix: "",
      };
      this.jobs.set(item.id, job);
      remember(job);
      this.emit();
      void this.drain();
    });
  }
  enqueue(session: string, origin: UploadOrigin, file: File, to: FileTarget, id = commandId()) {
    return this.add(
      {
        id,
        session,
        origin,
        spec: { root: to.root, path: to.path, name: file.name, size: file.size },
        offset: 0,
        phase: "queued",
      },
      file,
    );
  }
  restore(session: string, id: string, origin: UploadOrigin, status: UploadStatus) {
    return this.add({
      session,
      id,
      origin,
      spec: { root: status.root, path: status.path, name: status.name, size: status.size },
      offset: status.offset,
      phase: "reselect",
    });
  }
  async asset(session: string, origin: "chat" | "canvas", file: File): Promise<ManagedFile> {
    if (!resumable(file)) return api.uploadFile(session, file);
    const status = await this.enqueue(session, origin, file, { root: "workspace", path: "" });
    if (!status.asset) throw new Error(msg("manager.failed"));
    return status.asset;
  }
  pause(id: string) {
    const job = this.jobs.get(id);
    if (!job || !["sending", "queued"].includes(job.phase)) return;
    job.phase = "paused";
    job.controller?.abort();
    this.emit();
  }
  resume(id: string, file?: File) {
    const job = this.jobs.get(id);
    if (!job || !["paused", "reselect"].includes(job.phase)) return;
    if (file && (job.spec.name !== file.name || job.spec.size !== file.size)) {
      job.error = msg("manager.mismatch");
      this.emit();
      return;
    }
    if (file) {
      job.verified = 0;
      job.prefix = "";
      job.file = file;
    }
    if (!job.file) return;
    job.phase = "queued";
    job.error = undefined;
    this.emit();
    void this.drain();
  }
  async cancel(id: string) {
    const job = this.jobs.get(id);
    if (!job || ["finishing", "complete", "cancelling"].includes(job.phase)) return;
    job.phase = "cancelling";
    job.controller?.abort();
    this.emit();
    if (!job.controller) await this.discard(job);
  }
  private async discard(job: Job) {
    try {
      if (job.started && !job.receipt) await api.uploadChunk(job.session, job.id, "cancel=1");
    } catch (error) {
      if (!(error instanceof ApiError && error.status === 404)) {
        job.error = failure(error);
        job.phase = job.file ? "paused" : "reselect";
        this.emit();
        return;
      }
    }
    remember(job, true);
    this.jobs.delete(job.id);
    job.reject(new UploadCancelled());
    this.emit();
  }
  clearSaved(session: string, id: string) {
    remember({ session, id, origin: "files" }, true);
  }
  report(id: string, error: unknown) {
    const job = this.jobs.get(id);
    if (!job) return;
    job.error = failure(error);
    this.emit();
  }
  dismiss(id: string) {
    if (this.jobs.get(id)?.phase !== "complete") return;
    this.jobs.delete(id);
    this.emit();
  }
  forget(session?: string) {
    for (const job of this.jobs.values()) {
      if (session && session !== job.session) continue;
      job.controller?.abort();
      this.jobs.delete(job.id);
      job.reject(new UploadCancelled());
    }
    if (!session) {
      this.disposed = true;
      for (const timer of this.timers) clearTimeout(timer);
      this.timers.clear();
    }
    this.emit();
  }
  private async drain() {
    if (this.active || this.disposed) return;
    this.active = true;
    try {
      for (;;) {
        const job = Array.from(this.jobs.values()).find((item) => item.phase === "queued");
        if (!job?.file) return;
        const controller = new AbortController();
        job.controller = controller;
        job.phase = "sending";
        this.emit();
        try {
          const status = await this.send(job, job.file, controller.signal);
          if (!this.jobs.has(job.id)) continue;
          remember(job, true);
          job.resolve(status);
          job.file = undefined;
          job.phase = "complete";
          job.offset = job.spec.size;
          const timer = setTimeout(() => {
            this.timers.delete(timer);
            this.dismiss(job.id);
          }, 4500);
          this.timers.add(timer);
        } catch (error) {
          if (!this.jobs.has(job.id)) continue;
          if (controller.signal.aborted) {
            if (this.jobs.get(job.id)?.phase === "cancelling") await this.discard(job);
          } else {
            job.phase = job.file ? "paused" : "reselect";
            job.error = failure(error);
          }
        } finally {
          job.controller = undefined;
          this.emit();
        }
      }
    } finally {
      this.active = false;
    }
  }
  private async send(job: Job, file: File, signal: AbortSignal): Promise<Published> {
    let retries = 0;
    for (;;) {
      signal.throwIfAborted();
      try {
        // A failed metadata read must never publish a second copy on retry.
        job.receipt ??= await this.transfer(job, file, signal, () => {
          retries = 0;
        });
        signal.throwIfAborted();
        if (job.origin === "files") return job.receipt;
        const asset = await uploadedFile(job.session, job.receipt, signal);
        return { ...job.receipt, asset };
      } catch (error) {
        if (
          signal.aborted ||
          retries >= 3 ||
          (!(error instanceof TypeError) &&
            !(error instanceof ApiError && (error.status === 409 || error.status >= 500)))
        )
          throw error;
        await new Promise((resolve) => setTimeout(resolve, 500 * 2 ** retries++));
      }
    }
  }

  private async transfer(job: Job, file: File, signal: AbortSignal, progress: () => void) {
    const { session, id, spec } = job;
    job.started = true;
    let status = await api.beginUpload(session, id, spec);
    signal.throwIfAborted();
    if (status.done) return status;
    if (status.offset < job.verified) {
      job.verified = 0;
      job.prefix = "";
    }
    if (status.offset > file.size || status.offset < 0) throw new Error(msg("manager.mismatch"));
    while (job.verified < status.offset) {
      signal.throwIfAborted();
      const data = await file.slice(job.verified, job.verified + chunkSize).arrayBuffer();
      if (!data.byteLength) throw new Error(msg("manager.mismatch"));
      job.prefix = await extend(job.prefix, await digest(data));
      job.verified += data.byteLength;
    }
    if (job.verified !== status.offset || job.prefix !== status.prefix) {
      job.verified = 0;
      job.prefix = "";
      job.file = undefined;
      throw new Error(msg("manager.mismatch"));
    }
    job.offset = status.offset;
    this.emit();
    while (job.offset < file.size) {
      signal.throwIfAborted();
      const data = await file.slice(job.offset, job.offset + chunkSize).arrayBuffer();
      const sha = await digest(data);
      signal.throwIfAborted();
      status = await api.uploadChunk(
        session,
        id,
        `offset=${job.offset}&sha256=${sha}`,
        data,
        signal,
      );
      const prefix = await extend(job.prefix, sha);
      if (job.offset + data.byteLength !== status.offset || prefix !== status.prefix)
        throw new Error(msg("manager.mismatch"));
      job.prefix = prefix;
      job.verified = status.offset;
      job.offset = status.offset;
      progress();
      this.emit();
    }
    signal.throwIfAborted();
    job.phase = "finishing";
    this.emit();
    return api.uploadChunk(session, id, "finish=1");
  }
}

function uploadedFile(session: string, status: UploadStatus, signal: AbortSignal) {
  if (!status.done || !status.final_name) throw new Error(msg("manager.failed"));
  return api.fileMeta(
    session,
    {
      root: status.root,
      path: [status.path, status.final_name].filter(Boolean).join("/"),
    },
    signal,
  );
}
