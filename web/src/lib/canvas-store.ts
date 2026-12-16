import { diagnostic, msg } from "@/i18n";
import { ApiError, api, errorMessage, isApiError } from "./api";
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
import { indexCanvasOutputs } from "./canvas-creative";
import { invalidateCanvas, mergeCanvas, mergeOrderedCanvas } from "./canvas-document";
import { CanvasLive, type Head, type LiveUpdate } from "./canvas-live";
import { diffCanvas, rebaseHistory } from "./canvas-operations";
import { CanvasRecovery } from "./canvas-recovery";
import { rebaseConcurrentText, replaceRebasedText, type TextStates } from "./canvas-text";

interface CanvasSnapshot {
  operations: boolean;
  live: CanvasLive | null;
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
  serverRuns: boolean;
  recovered: boolean;
  offline: boolean;
  recoveryError: string | null;
}

/* One versioned board document uses one existing canvas record's meta field.
   Saves are serialized; an older response never replaces a newer local edit. */
export class CanvasStore {
  private snapshot: CanvasSnapshot = {
    operations: false,
    live: null,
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
    serverRuns: false,
    recovered: false,
    offline: false,
    recoveryError: null,
  };
  private listeners = new Set<() => void>();
  private past: CanvasDocument[] = [];
  private future: CanvasDocument[] = [];
  private recordId: string | null = null;
  private saved = JSON.stringify(emptyCanvas());
  private revision = "0";
  private seq = 0;
  private states: TextStates = {};
  private epoch = "";
  private queued?: LiveUpdate;
  private operationId: string = crypto.randomUUID();
  private retryable = false;
  private base = emptyCanvas();
  private remote: Head | null = null;
  private syncing: Promise<void> | null = null;
  private owner: string | null = null;
  private loading: Promise<void> | null = null;
  private saving: Promise<void> | null = null;
  private timer: ReturnType<typeof setTimeout> | null = null;
  private historyGroup: string | undefined;
  private historyTime = 0;
  private batchStarted?: number;

  private readonly recovery: CanvasRecovery;
  constructor(readonly sessionId: string) {
    this.recovery = new CanvasRecovery(sessionId);
  }
  getRevision = () => this.revision;

  connect = () => {
    const live = new CanvasLive(this.sessionId, {
      // During conflict review the local merge base can predate the server
      // cursor. Only resume patches from its actual saved document.
      head: () =>
        this.remote ?? {
          document: this.base,
          seq: this.seq,
          revision: this.revision,
          states: this.states,
          epoch: this.epoch,
        },
      status: (connected) => this.update({ live: connected ? live : null }),
      update: (next) => {
        if (this.saving || this.syncing) this.queued = next;
        else this.reconcile(next.board, next);
      },
      denied: () => {
        void this.sync();
      },
    });
    live.start();
    return live.stop;
  };
  private drain() {
    const next = this.queued;
    this.queued = undefined;
    if (next && this.snapshot.ready && next.seq >= this.seq) this.reconcile(next.board, next);
  }

  private outputIndex?: { items: CanvasItem[]; index: ReturnType<typeof indexCanvasOutputs> };
  getOutputIndex() {
    const document = this.getSnapshot().document;
    if (this.outputIndex?.items !== document.items)
      this.outputIndex = { items: document.items, index: indexCanvasOutputs(document) };
    return this.outputIndex.index;
  }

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
      .then(async (response) => {
        const { nodes } = response;
        if (getToken() !== this.owner) throw new Error(msg("canvas.theSignedInAccountChanged"));
        const records = nodes.filter(isCanvasRecord);
        if (records.length > 1)
          throw new Error(msg("canvas.multipleSavedBoardsWereFoundExportThemBefore"));
        const record = records[0];
        const document = record ? canvasSchema.parse(record.meta) : emptyCanvas();
        if (new Set(document.items.map((item) => item.id)).size !== document.items.length)
          throw new Error(msg("canvas.theSavedCanvasContainsDuplicateItemIDs"));
        this.recordId = record?.revision === "0" ? null : (record?.id ?? null);
        this.saved = JSON.stringify(document);
        this.revision = record?.revision ?? (record ? JSON.stringify(record.meta) : "0");
        this.base = document;
        this.seq = response.seq ?? 0;
        this.epoch = "";
        this.states = {};
        let recovered = document;
        let conflicts: string[] = [];
        try {
          const draft = response.role === "viewer" ? null : await this.recovery.read();
          if (draft) {
            const base = canvasSchema.parse(draft.base);
            const local = canvasSchema.parse(draft.document);
            const changes = response.operation_api
              ? rebaseConcurrentText(base, local, document)
              : { base, local };
            const merged = mergeCanvas(changes.base, changes.local, document);
            if (draft.operationId && JSON.stringify(base) === this.saved)
              this.operationId = draft.operationId;
            recovered = merged.document;
            conflicts = merged.conflicts;
            if (conflicts.length) {
              this.base = base;
              this.remote = {
                document,
                revision: this.revision,
                seq: this.seq,
                states: {},
                epoch: "",
              };
              recovered = local;
            }
          }
        } catch (error) {
          this.update({
            recoveryError: msg("canvas.localRecoveryUnavailable", { 0: errorMessage(error) }),
          });
        }
        if (getToken() !== this.owner) throw new Error(msg("canvas.theSignedInAccountChanged"));
        this.update({
          document: recovered,
          ready: true,
          dirty: JSON.stringify(recovered) !== this.saved,
          recovered: JSON.stringify(recovered) !== this.saved,
          conflicts,
          error: conflicts.length
            ? msg("canvas.aRecoveredDraftConflictsWithSavedChangesChoose")
            : null,
          operations: response.operation_api ?? false,
          role: response.role ?? "owner",
          members: response.members ?? [],
          comments: response.comments ?? [],
          serverRuns: response.workflow_api ?? false,
        });
        this.schedule();
      })
      .catch(async (error: unknown) => {
        if (
          !(isApiError(error) && [401, 403, 404].includes(error.status)) &&
          getToken() === this.owner
        ) {
          try {
            const draft = await this.recovery.read();
            if (draft && getToken() === this.owner) {
              const local = canvasSchema.parse(draft.document);
              this.base = canvasSchema.parse(draft.base);
              this.saved = JSON.stringify(this.base);
              this.operationId = draft.operationId ?? crypto.randomUUID();
              this.revision = draft.revision ?? "0";
              this.seq = draft.seq ?? 0;
              this.update({
                document: local,
                ready: true,
                role: "editor",
                dirty: true,
                recovered: true,
                offline: true,
                error: msg("canvas.offlineDraftRecoveredChangesStayOnThisDevice"),
              });
              return;
            }
          } catch (failure) {
            this.update({ recoveryError: errorMessage(failure) });
          }
        }
        this.update({ error: msg("canvas.couldNotOpenCanvas", { 0: errorMessage(error) }) });
      })
      .finally(() => {
        this.loading = null;
        this.update({ loading: false });
      });
    return this.loading;
  };

  applyGesture = (base: CanvasDocument, next: CanvasDocument) => {
    const latest = this.snapshot.document;
    if (base === latest) return this.change(next);
    if (this.snapshot.live) {
      const original = new Map(base.items.map((item) => [item.id, item]));
      const current = new Map(latest.items.map((item) => [item.id, item]));
      for (const item of next.items) {
        const before = original.get(item.id);
        if (
          !before ||
          (item.x === before.x &&
            item.y === before.y &&
            item.width === before.width &&
            item.height === before.height)
        )
          continue;
        const target = current.get(item.id);
        if (!target || target.locked)
          throw new Error(msg("canvas.thisCardChangedDuringTheDragTryAgain"));
      }
      return this.change(mergeOrderedCanvas(base, next, latest));
    }
    const merged = mergeCanvas(base, next, latest);
    if (merged.conflicts.length)
      throw new Error(msg("canvas.thisCardChangedDuringTheDragTryAgain"));
    this.change(merged.document);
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
      this.update({
        error: msg("canvas.canvasNotChanged", { 0: diagnostic(parsed.error.issues[0].message) }),
      });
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
    this.operationId = crypto.randomUUID();
    this.update({
      document,
      dirty: JSON.stringify(document) !== this.saved,
      canUndo: this.snapshot.role !== "viewer" && this.past.length > 0,
      canRedo: this.snapshot.role !== "viewer" && this.future.length > 0,
    });
    this.persistRecovery();
    this.schedule();
  }

  private persistRecovery() {
    const snapshot = this.snapshot;
    void this.recovery
      .write(
        snapshot.document,
        this.base,
        snapshot.dirty,
        this.snapshot.operations
          ? { operationId: this.operationId, revision: this.revision, seq: this.seq }
          : undefined,
      )
      .catch((error) => {
        this.update({
          recoveryError: msg("canvas.localRecoveryUnavailable", { 0: errorMessage(error) }),
        });
      });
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
    if (!this.snapshot.dirty || this.snapshot.error || this.snapshot.role === "viewer") {
      this.batchStarted = undefined;
      return;
    }
    this.batchStarted ??= Date.now();
    const delay = this.snapshot.live
      ? Math.max(0, Math.min(120, 500 - (Date.now() - this.batchStarted)))
      : 500;
    this.timer = setTimeout(() => void this.flush(), delay);
  }

  flush = (): Promise<void> => {
    if (this.snapshot.offline)
      return this.sync().then(() => (this.snapshot.offline ? undefined : this.flush()));
    if (this.timer) clearTimeout(this.timer);
    this.timer = null;
    this.batchStarted = undefined;
    if (this.saving) return this.saving;
    if (this.syncing) return this.syncing.then(() => this.flush());
    if (
      !this.snapshot.ready ||
      !this.snapshot.dirty ||
      this.snapshot.role === "viewer" ||
      this.snapshot.conflicts.length
    )
      return Promise.resolve();
    if (getToken() !== this.owner) {
      this.update({ error: msg("canvas.signInToTheOriginalAccountBeforeSaving") });
      return Promise.resolve();
    }
    const document = this.snapshot.document;
    const serialized = JSON.stringify(document);
    this.retryable = false;
    this.update({ saving: true, error: null });
    this.saving = this.save(document)
      .then((response) => {
        if (this.owner !== getToken()) return;
        this.saved = serialized;
        this.base = document;
        this.revision = response?.revision ?? serialized;
        this.retryable = false;
        this.update({ dirty: JSON.stringify(this.snapshot.document) !== serialized });
        this.persistRecovery();
      })
      .catch(async (error: unknown) => {
        try {
          if (isApiError(error) && [409, 403].includes(error.status)) {
            if (this.queued) this.drain();
            else this.reconcile(await api.listCanvas(this.sessionId));
            if (error.status === 403 && this.snapshot.role !== "viewer") {
              this.update({ error: msg("canvas.canvasNotSavedPermissionDeniedForThisEdit") });
            }
          } else {
            this.retryable =
              this.snapshot.operations && (!isApiError(error) || error.status >= 500);
            this.update({ error: msg("canvas.canvasNotSaved", { 0: errorMessage(error) }) });
          }
        } catch (failure) {
          this.update({ error: msg("canvas.canvasNotSaved", { 0: errorMessage(failure) }) });
        }
      })
      .finally(() => {
        this.saving = null;
        this.update({ saving: false });
        this.drain();
        this.schedule();
      });
    return this.saving;
  };

  private async save(document: CanvasDocument) {
    if (this.snapshot.operations) {
      const delta = diffCanvas(this.base, document);
      if (this.snapshot.live) {
        const result = await this.snapshot.live.edit(
          this.operationId,
          this.revision,
          this.seq,
          delta,
        );
        this.seq = result.seq;
        this.states = result.states;
        this.epoch = result.epoch;
        return result;
      }
      const payload =
        new TextEncoder().encode(JSON.stringify(delta)).length > 500 * 1024
          ? { v: 1, snapshot: true }
          : delta;
      const response = await api.saveCanvasOperation(
        this.sessionId,
        document,
        this.revision,
        this.operationId,
        payload,
      );
      if (response.replayed) throw new ApiError(409, msg("canvas.reconcileReplayedOperation"));
      this.seq = response.seq;
      this.recordId = response.id;
      this.states = {};
      this.epoch = "";
      return response;
    }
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
            error: msg("canvas.canvasAccessIsNoLongerAvailable"),
            canUndo: false,
            canRedo: false,
          });
          this.past = [];
          this.future = [];
          this.base = emptyCanvas();
          this.remote = null;
          void this.recovery.write(emptyCanvas(), emptyCanvas(), false).catch(() => {});
        } else
          this.update({
            error: msg("canvas.canvasSynchronizationFailed", { 0: errorMessage(error) }),
          });
      })
      .finally(() => {
        this.syncing = null;
        this.drain();
      });
    return this.syncing;
  };

  private reconcile(response: CanvasResponse, live?: LiveUpdate) {
    if (getToken() !== this.owner) return;
    const record = response.nodes.find(isCanvasRecord);
    const revision = record?.revision ?? (record ? JSON.stringify(record.meta) : "0");
    const wasViewer = this.snapshot.role === "viewer";
    const wasOffline = this.snapshot.offline;
    const oldStates = this.states;
    const same = revision === this.revision && (response.seq ?? 0) === this.seq;
    const states = live?.states ?? (same ? oldStates : {});
    const advance = () => {
      this.states = states;
      this.epoch = live?.epoch ?? (same ? this.epoch : "");
      this.seq = response.seq ?? 0;
    };
    const metadata = {
      operations: response.operation_api ?? false,
      role: response.role ?? "owner",
      members: response.members ?? [],
      comments: response.comments ?? [],
      serverRuns: response.workflow_api ?? false,
      offline: false,
    };
    const unchanged = same && !this.remote && !(response.role === "viewer" && !wasViewer);
    // The board revision covers the document, but not collaboration metadata.
    // Validate changed documents before publishing anything from the response.
    const remote = unchanged ? this.base : record ? canvasSchema.parse(record.meta) : emptyCanvas();
    if (
      wasOffline ||
      metadata.operations !== this.snapshot.operations ||
      metadata.role !== this.snapshot.role ||
      metadata.serverRuns !== this.snapshot.serverRuns ||
      JSON.stringify(metadata.members) !== JSON.stringify(this.snapshot.members) ||
      JSON.stringify(metadata.comments) !== JSON.stringify(this.snapshot.comments)
    )
      this.update(metadata);
    if (response.role === "viewer" && (!wasViewer || !same)) {
      // Keep any outstanding draft in recovery storage, outside the read-only board.
      advance();
      this.base = remote;
      this.saved = JSON.stringify(remote);
      this.revision = revision;
      this.recordId = record?.id ?? null;
      this.remote = null;
      this.past = [];
      this.future = [];
      this.historyGroup = undefined;
      this.update({
        document: remote,
        dirty: false,
        recovered: false,
        conflicts: [],
        canUndo: false,
        canRedo: false,
        error: this.snapshot.dirty
          ? msg("canvas.editingAccessChangedReopenWithEditAccessTo")
          : null,
      });
      this.schedule();
      return;
    }
    if (unchanged) {
      advance();
      if (
        this.retryable ||
        this.snapshot.error?.startsWith(msg("canvas.canvasSynchronizationFailedLabel")) ||
        this.snapshot.error?.startsWith(msg("canvas.offlineDraftRecovered"))
      )
        this.update({ error: null });
      this.schedule();
      return;
    }
    const text = response.operation_api
      ? rebaseConcurrentText(this.base, this.snapshot.document, remote, oldStates, states)
      : { base: this.base, local: this.snapshot.document };
    const merged = mergeCanvas(text.base, text.local, remote);
    if (
      live &&
      this.snapshot.dirty &&
      !wasOffline &&
      !this.remote &&
      !merged.conflicts.some((key) => key.endsWith(".text") || key.endsWith(".prompt"))
    ) {
      try {
        merged.document = mergeOrderedCanvas(text.base, text.local, remote);
        merged.conflicts = [];
      } catch {
        // Invalid graphs need explicit review before publishing.
      }
    }
    merged.document = invalidateCanvas(remote, merged.document);
    if (merged.conflicts.length) {
      this.remote = {
        document: remote,
        revision,
        seq: response.seq ?? 0,
        states,
        epoch: live?.epoch ?? "",
      };
      this.update({
        conflicts: merged.conflicts,
        error: msg("canvas.someCanvasItemsChangedInAnotherEditorChoose"),
      });
      return;
    }
    const previousBase = this.base;
    advance();
    this.operationId = crypto.randomUUID();
    this.retryable = false;
    this.revision = revision;
    this.recordId = record?.id ?? null;
    this.base = remote;
    this.saved = JSON.stringify(remote);
    this.remote = null;
    const rebase = (history: CanvasDocument[]) => {
      let previous = JSON.stringify(merged.document);
      const rebased: CanvasDocument[] = [];
      for (const entry of [...history].reverse()) {
        try {
          const restored = rebaseHistory(previousBase, entry, remote);
          const next = response.operation_api
            ? replaceRebasedText(previousBase, entry, remote, restored, oldStates, states)
            : restored;
          const valid = invalidateCanvas(remote, canvasSchema.parse(next));
          const serialized = JSON.stringify(valid);
          if (previous !== serialized) rebased.push(valid);
          previous = serialized;
        } catch {
          // Drop an undo entry that can no longer form a valid graph.
        }
      }
      return rebased.reverse();
    };
    this.past = rebase(this.past);
    this.future = rebase(this.future);
    this.update({
      document: merged.document,
      dirty: JSON.stringify(merged.document) !== this.saved,
      conflicts: [],
      error: null,
      canUndo: this.past.length > 0 && this.snapshot.role !== "viewer",
      canRedo: this.future.length > 0 && this.snapshot.role !== "viewer",
    });
    this.schedule();
    this.persistRecovery();
  }

  resolveConflict = (keepLocal: boolean) => {
    if (!this.remote) return;
    const remote = this.remote;
    const text =
      keepLocal && this.snapshot.operations
        ? rebaseConcurrentText(
            this.base,
            this.snapshot.document,
            remote.document,
            this.states,
            remote.states,
          )
        : { base: this.base, local: this.snapshot.document };
    const resolved = keepLocal
      ? mergeCanvas(text.base, text.local, remote.document, true).document
      : remote.document;
    const document = invalidateCanvas(remote.document, resolved);
    this.operationId = crypto.randomUUID();
    this.states = remote.states;
    this.epoch = remote.epoch;
    this.seq = remote.seq;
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
    this.persistRecovery();
    this.schedule();
  };
}
