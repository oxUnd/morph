import { api, errorMessage, isApiError } from "./api";
import { getToken } from "./auth";
import {
  type CanvasComment,
  type CanvasDocument,
  type CanvasItem,
  type CanvasMember,
  type CanvasResponse,
  canvasSchema,
  emptyCanvas,
  isCanvasRecord,
} from "./canvas";
import { invalidateCanvas, mergeCanvas } from "./canvas-document";

interface CanvasSnapshot {
  document: CanvasDocument;
  ready: boolean;
  loading: boolean;
  dirty: boolean;
  saving: boolean;
  error: string | null;
  canUndo: boolean;
  canRedo: boolean;
  role: "owner" | "editor" | "viewer";
  members: CanvasMember[];
  comments: CanvasComment[];
  conflicts: string[];
}

/* One versioned board document uses one existing canvas record's meta field.
   Saves are serialized; an older response never replaces a newer local edit. */
export class CanvasStore {
  private snapshot: CanvasSnapshot = {
    document: emptyCanvas(),
    ready: false,
    loading: false,
    dirty: false,
    saving: false,
    error: null,
    canUndo: false,
    canRedo: false,
    role: "owner",
    members: [],
    comments: [],
    conflicts: [],
  };
  private listeners = new Set<() => void>();
  private past: CanvasDocument[] = [];
  private future: CanvasDocument[] = [];
  private recordId: string | null = null;
  private saved = JSON.stringify(emptyCanvas());
  private revision = "0";
  private base = emptyCanvas();
  private remote: { document: CanvasDocument; revision: string } | null = null;
  private syncing: Promise<void> | null = null;
  private owner: string | null = null;
  private loading: Promise<void> | null = null;
  private saving: Promise<void> | null = null;
  private timer: ReturnType<typeof setTimeout> | null = null;
  private historyGroup: string | undefined;
  private historyTime = 0;

  constructor(readonly sessionId: string) {}

  getSnapshot = () => this.snapshot;
  subscribe = (listener: () => void) => {
    this.listeners.add(listener);
    return () => this.listeners.delete(listener);
  };
  private update(patch: Partial<CanvasSnapshot>) {
    this.snapshot = { ...this.snapshot, ...patch };
    for (const listener of this.listeners) listener();
  }

  load = (): Promise<void> => {
    if (this.snapshot.ready) return Promise.resolve();
    if (this.loading) return this.loading;
    this.owner = getToken();
    this.update({ loading: true, error: null });
    this.loading = api
      .listCanvas(this.sessionId)
      .then((response) => {
        const { nodes } = response;
        if (getToken() !== this.owner) throw new Error("The signed-in account changed.");
        const records = nodes.filter(isCanvasRecord);
        if (records.length > 1)
          throw new Error("Multiple saved boards were found. Export them before editing.");
        const record = records[0];
        const document = record ? canvasSchema.parse(record.meta) : emptyCanvas();
        if (new Set(document.items.map((item) => item.id)).size !== document.items.length)
          throw new Error("The saved canvas contains duplicate item IDs.");
        this.recordId = record?.revision === "0" ? null : (record?.id ?? null);
        this.saved = JSON.stringify(document);
        this.revision = record?.revision ?? (record ? JSON.stringify(record.meta) : "0");
        this.base = document;
        this.update({
          document,
          ready: true,
          dirty: false,
          role: response.role ?? "owner",
          members: response.members ?? [],
          comments: response.comments ?? [],
        });
      })
      .catch((error: unknown) =>
        this.update({ error: `Could not open canvas: ${errorMessage(error)}` }),
      )
      .finally(() => {
        this.loading = null;
        this.update({ loading: false });
      });
    return this.loading;
  };

  edit = (items: CanvasItem[], group?: string) => {
    const ids = new Set(items.map((item) => item.id));
    this.change(
      {
        ...this.snapshot.document,
        items: items.map((item) =>
          item.group && !ids.has(item.group) ? { ...item, group: undefined } : item,
        ),
        ...(this.snapshot.document.edges
          ? {
              edges: this.snapshot.document.edges.filter(
                (edge) => ids.has(edge.source) && ids.has(edge.target),
              ),
            }
          : {}),
      },
      group,
    );
  };

  change = (next: CanvasDocument, group?: string) => {
    if (!this.snapshot.ready || this.snapshot.role === "viewer") return;
    const parsed = canvasSchema.safeParse(next);
    if (!parsed.success) {
      this.update({ error: `Canvas not changed: ${parsed.error.issues[0].message}` });
      return;
    }
    const document = invalidateCanvas(this.snapshot.document, parsed.data);
    if (JSON.stringify(document) === JSON.stringify(this.snapshot.document)) return;
    if (!group || group !== this.historyGroup || Date.now() - this.historyTime > 1000)
      this.past = [...this.past.slice(-49), this.snapshot.document];
    this.historyGroup = group;
    this.historyTime = Date.now();
    this.future = [];
    this.replace(document);
  };

  private replace(document: CanvasDocument) {
    this.update({
      document,
      dirty: JSON.stringify(document) !== this.saved,
      canUndo: this.snapshot.role !== "viewer" && this.past.length > 0,
      canRedo: this.snapshot.role !== "viewer" && this.future.length > 0,
    });
    this.schedule();
  }

  undo = () => {
    this.historyGroup = undefined;
    if (this.snapshot.role === "viewer") return;
    const document = this.past.pop();
    if (!document) return;
    this.future.push(this.snapshot.document);
    this.replace(document);
  };
  redo = () => {
    this.historyGroup = undefined;
    if (this.snapshot.role === "viewer") return;
    const document = this.future.pop();
    if (!document) return;
    this.past.push(this.snapshot.document);
    this.replace(document);
  };

  private schedule() {
    if (this.timer) clearTimeout(this.timer);
    if (this.snapshot.dirty && !this.snapshot.error)
      this.timer = setTimeout(() => void this.flush(), 500);
  }

  flush = (): Promise<void> => {
    if (this.timer) clearTimeout(this.timer);
    this.timer = null;
    if (this.saving) return this.saving;
    if (
      !this.snapshot.ready ||
      !this.snapshot.dirty ||
      this.snapshot.role === "viewer" ||
      this.snapshot.conflicts.length
    )
      return Promise.resolve();
    if (getToken() !== this.owner) {
      this.update({ error: "Sign in to the original account before saving this canvas." });
      return Promise.resolve();
    }
    const document = this.snapshot.document;
    const serialized = JSON.stringify(document);
    this.update({ saving: true, error: null });
    this.saving = this.save(document)
      .then((response) => {
        this.saved = serialized;
        this.base = document;
        this.revision = response?.revision ?? serialized;
        this.update({ dirty: JSON.stringify(this.snapshot.document) !== serialized });
      })
      .catch(async (error: unknown) => {
        try {
          if (isApiError(error) && error.status === 409)
            this.reconcile(await api.listCanvas(this.sessionId));
          else this.update({ error: `Canvas not saved: ${errorMessage(error)}` });
        } catch (failure) {
          this.update({ error: `Canvas not saved: ${errorMessage(failure)}` });
        }
      })
      .finally(() => {
        this.saving = null;
        this.update({ saving: false });
        this.schedule();
      });
    return this.saving;
  };

  private async save(document: CanvasDocument) {
    if (this.revision === "0") {
      const response = await api.createCanvas(this.sessionId, document);
      this.recordId = response.id;
      return response;
    }
    return api.saveCanvas(this.sessionId, this.recordId ?? "board", document, this.revision);
  }

  sync = (): Promise<void> => {
    if (!this.snapshot.ready || this.saving || getToken() !== this.owner) return Promise.resolve();
    if (this.syncing) return this.syncing;
    this.syncing = api
      .listCanvas(this.sessionId)
      .then((response) => this.reconcile(response))
      .catch((error: unknown) => {
        if (isApiError(error) && [401, 403, 404].includes(error.status)) {
          this.update({
            ready: false,
            role: "viewer",
            document: emptyCanvas(),
            members: [],
            comments: [],
            conflicts: [],
            dirty: false,
            error: "Canvas access is no longer available.",
            canUndo: false,
            canRedo: false,
          });
          this.past = [];
          this.future = [];
          this.base = emptyCanvas();
          this.remote = null;
        } else this.update({ error: `Canvas synchronization failed: ${errorMessage(error)}` });
      })
      .finally(() => {
        this.syncing = null;
      });
    return this.syncing;
  };

  private reconcile(response: CanvasResponse) {
    if (getToken() !== this.owner) return;
    const record = response.nodes.find(isCanvasRecord);
    const remote = record ? canvasSchema.parse(record.meta) : emptyCanvas();
    const revision = record?.revision ?? (record ? JSON.stringify(record.meta) : "0");
    this.update({
      role: response.role ?? "owner",
      members: response.members ?? [],
      comments: response.comments ?? [],
    });
    if (revision === this.revision) {
      if (this.snapshot.error?.startsWith("Canvas synchronization failed:"))
        this.update({ error: null });
      return;
    }
    const merged = mergeCanvas(this.base, this.snapshot.document, remote);
    merged.document = invalidateCanvas(this.base, merged.document);
    if (merged.conflicts.length) {
      this.remote = { document: remote, revision };
      this.update({
        conflicts: merged.conflicts,
        error: "Some canvas items changed in another editor. Choose which changes to keep.",
      });
      return;
    }
    this.revision = revision;
    this.recordId = record?.id ?? null;
    this.base = remote;
    this.saved = JSON.stringify(remote);
    this.remote = null;
    this.past = [];
    this.future = [];
    this.update({
      document: merged.document,
      dirty: JSON.stringify(merged.document) !== this.saved,
      conflicts: [],
      error: null,
      canUndo: false,
      canRedo: false,
    });
    this.schedule();
  }

  resolveConflict = (keepLocal: boolean) => {
    if (!this.remote) return;
    const remote = this.remote;
    const resolved = keepLocal
      ? mergeCanvas(this.base, this.snapshot.document, remote.document, true).document
      : remote.document;
    const document = invalidateCanvas(this.base, resolved);
    this.revision = remote.revision;
    this.base = remote.document;
    this.saved = JSON.stringify(remote.document);
    this.remote = null;
    this.past = [];
    this.future = [];
    this.update({
      document,
      dirty: JSON.stringify(document) !== this.saved,
      conflicts: [],
      error: null,
      canUndo: false,
      canRedo: false,
    });
    this.schedule();
  };
}
