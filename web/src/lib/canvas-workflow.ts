import { api, errorMessage } from "./api";
import { type CanvasDocument, type CanvasItem, canvasFile } from "./canvas";
import {
  currentVersion,
  generationVersions,
  recordVersions,
  sameCanvasFile,
  versionFile,
} from "./canvas-creative";
import { workflowOrder } from "./canvas-document";
import { canvasDeadline, canvasRequest } from "./canvas-request";
import type { CanvasResource, CanvasRunState } from "./canvas-resources";
import { canvasSelectionContext } from "./canvas-selection";
import { editFiles, taskInputs, taskOf } from "./canvas-tasks";
import type { ManagedFile } from "./files";
import type { SessionStream } from "./session-streams";

type Generation = Extract<CanvasItem, { kind: "generation" }>;

export async function workflowFingerprint(document: CanvasDocument, id: string): Promise<string> {
  function input(id: string, active: Set<string>, includeOutput = false): unknown {
    if (active.has(id)) throw new Error("Workflow connections contain a cycle.");
    const item = document.items.find((item) => item.id === id);
    if (!item) throw new Error("A workflow input was removed.");
    if (item.kind === "note") return { id, text: item.text };
    if (item.kind === "file") return { id, file: item.file };
    if (item.kind !== "generation") return { id };
    const next = new Set([...active, id]);
    return {
      id,
      modality: item.modality,
      prompt: item.prompt,
      settings: item.settings,
      ...(includeOutput
        ? {
            output_text: item.output_text,
            version_text: currentVersion(document, item)?.text,
            active_version: item.active_version,
            outputs: (currentVersion(document, item)?.file_id
              ? [currentVersion(document, item)?.file_id]
              : item.output_ids
            )?.map((id) => {
              const output = document.items.find((output) => output.id === id);
              return output?.kind === "file" ? output.file : undefined;
            }),
          }
        : {}),
      roles: taskOf(item)
        ? document.edges?.filter((edge) => edge.target === id).map((edge) => edge.role)
        : undefined,
      inputs: (document.edges ?? [])
        .filter((edge) => edge.target === id)
        .map((edge) => input(edge.source, next, true)),
    };
  }
  const digest = await crypto.subtle.digest(
    "SHA-256",
    new TextEncoder().encode(JSON.stringify(input(id, new Set()))),
  );
  return [...new Uint8Array(digest)].map((byte) => byte.toString(16).padStart(2, "0")).join("");
}
interface WorkflowSnapshot {
  taskTurn?: string;
  remoteStatus?: CanvasRunState["status"];
  queues?: Record<string, { call: string; text: string }>;
  running: boolean;
  completed: number;
  total: number;
  current: string | null;
  active: string[];
  error: string | null;
  steps: CanvasRunState["steps"];
}

export class CanvasWorkflow {
  private state: WorkflowSnapshot = {
    running: false,
    completed: 0,
    total: 0,
    current: null,
    active: [],
    error: null,
    steps: [],
  };
  private listeners = new Set<() => void>();
  private controller: AbortController | null = null;
  private turnId: string | null = null;
  private remoteId: string | null = null;
  private remoteTimer: ReturnType<typeof setTimeout> | null = null;
  private remoteRelease: (() => void) | null = null;
  private remoteSubmitting = false;
  private remoteSyncing = false;
  private remoteEpoch = 0;
  constructor(private stream: SessionStream) {}
  getSnapshot = () => this.state;
  subscribe = (listener: () => void) => {
    this.listeners.add(listener);
    return () => this.listeners.delete(listener);
  };
  toolQueue(agent: string, call: string, text?: string) {
    if (!this.state.running || !agent || !call) return;
    const queues = { ...this.state.queues };
    if (text) queues[agent] = { call, text };
    else if (queues[agent]?.call === call) delete queues[agent];
    else return;
    this.update({ queues });
  }
  private update(patch: Partial<WorkflowSnapshot>) {
    if (patch.running === false) patch.queues = {};
    this.state = { ...this.state, ...patch };
    for (const listener of this.listeners) listener();
  }
  private node(id: string): Generation {
    const item = this.stream.canvas.getSnapshot().document.items.find((item) => item.id === id);
    if (item?.kind !== "generation")
      throw new Error("A workflow node was removed during execution.");
    return item;
  }
  private patch(id: string, patch: Partial<Generation>) {
    this.stream.canvas.edit(
      this.stream.canvas
        .getSnapshot()
        .document.items.map((item) =>
          item.id === id && item.kind === "generation" ? { ...item, ...patch } : item,
        ),
    );
  }
  run = async (targets: string[], revision?: { nodeId: string; versionId: string }) => {
    if (this.state.running) return;
    const snapshot = this.stream.canvas.getSnapshot();
    const task = targets.some((id) =>
      taskOf(snapshot.document.items.find((item) => item.id === id)),
    );
    if (task && (targets.length !== 1 || revision)) {
      this.update({
        error:
          "Run each task separately using its saved inputs. Select only generation steps for a batch.",
      });
      return;
    }
    if (snapshot.serverRuns && !task) {
      await this.runRemote(targets, revision);
      return;
    }
    const store = this.stream.canvas;
    const session = this.stream.getSnapshot();
    if (store.getSnapshot().role !== "owner") {
      this.update({ error: "Only the conversation owner can execute model workflows." });
      return;
    }
    if (session.state.turnId || session.sending || session.stopping) {
      this.update({ error: "Finish the active conversation turn before starting a workflow." });
      return;
    }
    const document = store.getSnapshot().document;
    const revisionNode = revision
      ? document.items.find((item) => item.id === revision.nodeId)
      : undefined;
    const sourceVersion =
      revisionNode?.kind === "generation"
        ? generationVersions(document, revisionNode).find(
            (version) => version.id === revision?.versionId,
          )
        : undefined;
    if (
      revision &&
      (!targets.includes(revision.nodeId) ||
        !sourceVersion ||
        (sourceVersion.file_id && !versionFile(document, sourceVersion)))
    ) {
      this.update({ error: "Choose an available result before revising it." });
      return;
    }
    const order = workflowOrder(document, targets);
    if (!order.length) {
      this.update({ error: "Select a generation node, or add one first." });
      return;
    }
    this.controller = new AbortController();
    const signal = this.controller.signal;
    let stepDeadline: ReturnType<typeof canvasDeadline> | undefined;
    const release = this.stream.retain();
    this.remoteEpoch++;
    this.update({
      running: true,
      completed: 0,
      total: order.length,
      error: null,
      steps: [],
      remoteStatus: undefined,
      active: [],
    });
    try {
      for (const id of order) {
        stepDeadline?.dispose();
        stepDeadline = canvasDeadline(signal);
        const stepSignal = stepDeadline.signal;
        signal.throwIfAborted();
        const node = this.node(id);
        const operation = taskOf(node);
        if (task !== !!operation) throw new Error("The task changed. Review its inputs and retry.");
        if (
          node.settings?.model ||
          node.settings?.model_key ||
          node.settings?.style ||
          node.settings?.seed !== undefined ||
          (node.settings?.count ?? 1) > 1 ||
          (!operation && node.settings?.operation && node.settings.operation !== "generate")
        )
          throw new Error(
            "Update the canvas server to use structured model settings, batches and local model edits.",
          );
        if (!node.prompt.trim())
          throw new Error("Enter a prompt before running this generation node.");
        const fingerprint = await workflowFingerprint(store.getSnapshot().document, id);
        signal.throwIfAborted();
        if (
          node.status === "completed" &&
          node.fingerprint === fingerprint &&
          !targets.includes(id)
        ) {
          this.update({ completed: this.state.completed + 1 });
          continue;
        }
        if (node.locked) throw new Error("Unlock this creation step before running it.");
        if (generationVersions(store.getSnapshot().document, node).length >= 300)
          throw new Error(
            "This step reached its 300-version limit. Create a new step to continue.",
          );
        this.update({ current: id });
        if (!operation)
          this.patch(id, { status: "running", error: undefined, run_turn_id: undefined });
        await canvasRequest(store.flush(), stepSignal);
        signal.throwIfAborted();
        if (store.getSnapshot().dirty || store.getSnapshot().error)
          throw new Error("Save the canvas and resolve synchronization conflicts before running.");
        const current = store.getSnapshot().document;
        if (operation) {
          if (
            store.getSnapshot().conflicts.length ||
            store.getSnapshot().role !== "owner" ||
            this.node(id).locked ||
            (await workflowFingerprint(current, id)) !== fingerprint
          )
            throw new Error("Task inputs changed. Review and run again.");
          stepSignal.throwIfAborted();
          if (operation !== "agent") {
            const files = editFiles(current, node, operation);
            const output = await canvasRequest(
              api.processMedia(this.stream.id, node.settings ?? {}, files, stepSignal),
              stepSignal,
            );
            if (!output.mime.startsWith(`${node.modality}/`))
              throw new Error("Unexpected processed file type.");
            await this.finishTask(node, fingerprint, [output], "", stepSignal);
            continue;
          }
        }
        const inputs = (current.edges ?? [])
          .filter((edge) => edge.target === id)
          .map((edge) => current.items.find((item) => item.id === edge.source))
          .filter((item): item is CanvasItem => !!item);
        for (const input of inputs) {
          if (input.kind === "generation") {
            const version = currentVersion(current, input);
            if (version?.file_id && !versionFile(current, version))
              throw new Error(
                "A connected step's selected result was removed. Restore it or select another version before generating.",
              );
          }
        }
        const references = inputs.flatMap((item) =>
          item.kind === "file"
            ? [item.file]
            : item.kind === "generation"
              ? [versionFile(current, currentVersion(current, item))?.file].filter((file) => !!file)
              : [],
        );
        const revising = revision?.nodeId === id ? sourceVersion : undefined;
        const revisionFile = revising ? versionFile(current, revising)?.file : undefined;
        if (revisionFile) references.push(revisionFile);
        const files = references.filter(
          (file, index) => references.findIndex((other) => sameCanvasFile(file, other)) === index,
        );
        if (files.length > 16)
          throw new Error("A generation node can have up to 16 reference files.");
        const text = inputs.flatMap((item) =>
          item.kind === "note"
            ? [item.text]
            : item.kind === "generation" && item.output_text
              ? [item.output_text]
              : [],
        );
        const selected =
          operation === "agent"
            ? canvasSelectionContext(current, taskInputs(current, id))
            : undefined;
        const prompt = selected
          ? [
              node.prompt,
              "Work on these existing Canvas inputs in this Chat. Preserve the originals and do not run upstream steps. Use local tools such as FFmpeg for media editing. Do not call generation models unless explicitly requested. Return Markdown links to each new file using morph-file://workspace/ or morph-file://output/ with a relative path.",
              selected.context,
              selected.notes,
            ]
              .filter(Boolean)
              .join("\n\n")
          : [
              `Run this ${node.modality} generation step using the configured ${node.modality} model and normal tool permissions.`,
              `Requested result:\n${node.prompt}`,
              revising
                ? "Revise the selected previous result according to the requested direction. Use it as the starting point and preserve the previous file."
                : "",
              revising?.text ? `Selected previous result:\n${revising.text}` : "",
              node.settings?.size ? `Requested size: ${node.settings.size}` : "",
              node.settings?.duration
                ? `Requested duration: ${node.settings.duration} seconds.`
                : "",
              text.length ? `Connected input text:\n${text.join("\n\n")}` : "",
              "Return the generated content or files. Keep original reference files unchanged.",
            ]
              .filter(Boolean)
              .join("\n\n");
        const submitted = this.stream
          .submitCanvasPrompt(prompt, selected?.files ?? files)
          .then((id) => {
            if (id && stepSignal.aborted)
              void api.postAction(this.stream.id, "cancel", { turn_id: id }).catch(() => {});
            return id;
          });
        this.turnId = (await canvasRequest(submitted, stepSignal)) ?? null;
        if (!this.turnId) throw new Error("The workflow turn was not accepted.");
        if (!operation) this.patch(id, { run_turn_id: this.turnId });
        else this.update({ taskTurn: this.turnId });
        await canvasRequest(this.waitForTurn(this.turnId, stepSignal), stepSignal);
        signal.throwIfAborted();
        const turnId = this.turnId;
        const final = this.stream
          .getSnapshot()
          .state.items.flatMap((item) =>
            item.kind === "final" && item.turnId === turnId ? [item.text] : [],
          )
          .join("\n\n");
        const results = [];
        for (let offset = 0, page = 0; page < 10; page++) {
          const response = await canvasRequest(
            api.listArtifacts(this.stream.id, offset, stepSignal),
            stepSignal,
          );
          results.push(
            ...response.items.filter(
              (artifact) => artifact.turn_id === turnId || artifact.generation?.turn_id === turnId,
            ),
          );
          if (!response.has_more || !response.limit) break;
          offset += response.limit;
        }
        const outputs = [];
        for (const artifact of results) {
          if (
            !operation &&
            (node.modality === "text" || !artifact.mime.startsWith(`${node.modality}/`))
          )
            continue;
          outputs.push(
            await canvasRequest(
              api.fileMeta(this.stream.id, { path: "", artifact: artifact.id }, stepSignal),
              stepSignal,
            ),
          );
        }
        if (operation === "agent") {
          if (!outputs.length && !final.trim())
            throw new Error("No response was returned. Check Chat before retrying.");
          await this.finishTask(
            node,
            fingerprint,
            outputs,
            final || "Files saved to the canvas.",
            stepSignal,
          );
          continue;
        }
        if (node.modality !== "text" && !outputs.length)
          throw new Error(
            "This turn produced no matching media files. Check the conversation for model or tool errors.",
          );
        if (node.modality === "text" && !final.trim())
          throw new Error(
            "This turn produced no final text. Check the conversation before retrying.",
          );
        store.change(
          recordVersions(store.getSnapshot().document, id, outputs, final, turnId, node.prompt),
        );
        if (store.getSnapshot().error) throw new Error(store.getSnapshot().error as string);
        this.patch(id, {
          status:
            (await workflowFingerprint(store.getSnapshot().document, id)) === fingerprint
              ? "completed"
              : "stale",
          fingerprint,
        });
        await canvasRequest(store.flush(), stepSignal);
        this.update({ completed: this.state.completed + 1 });
        this.turnId = null;
      }
    } catch (error) {
      const cancelled = signal.aborted;
      const local =
        task &&
        !this.turnId &&
        taskOf(document.items.find((item) => item.id === this.state.current)) !== "agent";
      if (this.state.current)
        this.patch(this.state.current, {
          status: cancelled ? "cancelled" : "failed",
          error: cancelled
            ? local
              ? "Stopped waiting. The file may still be saved in Files."
              : "Cancellation requested; completed outputs remain in the conversation."
            : errorMessage(error).slice(0, 2000),
        });
      this.update({
        error: cancelled
          ? local
            ? "Stopped waiting. Check Files before retrying."
            : "Workflow stopped. Completed effects and files are retained."
          : errorMessage(error),
      });
      if (this.turnId && this.stream.getSnapshot().state.turnId === this.turnId)
        void this.stream.stop().catch(() => {});
    } finally {
      stepDeadline?.dispose();
      this.controller = null;
      this.turnId = null;
      this.update({ running: false, current: null, taskTurn: undefined });
      release();
      void store.flush();
    }
  };
  private async finishTask(
    node: Generation,
    fingerprint: string,
    files: ManagedFile[],
    text: string,
    signal: AbortSignal,
  ) {
    const store = this.stream.canvas;
    const current = store.getSnapshot().document;
    const changed = (await workflowFingerprint(current, node.id)) !== fingerprint;
    signal.throwIfAborted();
    if (
      changed ||
      store.getSnapshot().document !== current ||
      this.node(node.id).locked ||
      store.getSnapshot().role !== "owner"
    )
      throw new Error("Task changed. Files remain in the session.");
    const turn = this.turnId ?? undefined;
    const result = recordVersions(current, node.id, files, text, turn, node.prompt);
    if (node.modality === "text") {
      let offset = 0;
      for (const file of files) {
        if (result.items.some((item) => item.kind === "file" && sameCanvasFile(item.file, file)))
          continue;
        result.items.push({
          id: crypto.randomUUID(),
          kind: "file",
          file: canvasFile(file),
          provenance: { turn_id: turn, prompt: node.prompt },
          x: Math.min(100000, node.x + node.width + 48 + (offset % 3) * 312),
          y: Math.min(100000, node.y + Math.floor(offset / 3) * 272),
          width: 280,
          height: 240,
        });
        offset++;
      }
    }
    store.change({
      ...result,
      items: result.items.map((item) =>
        item.id === node.id && item.kind === "generation"
          ? { ...item, status: "completed", error: undefined, run_turn_id: turn, fingerprint }
          : item,
      ),
    });
    await canvasRequest(store.flush(), signal);
    if (store.getSnapshot().error || store.getSnapshot().dirty)
      throw new Error(store.getSnapshot().error || "Could not save the task result.");
    this.update({ completed: 1 });
  }
  cancel = async (nodeId?: string) => {
    this.remoteEpoch++;
    if (!nodeId) this.controller?.abort();
    if (this.remoteId) {
      try {
        this.acceptRemote(
          await (nodeId
            ? api.cancelCanvasRun(this.stream.id, this.remoteId, nodeId)
            : api.cancelCanvasRun(this.stream.id, this.remoteId)),
        );
      } catch (error) {
        this.update({
          error: `Could not confirm ${nodeId ? "branch" : "workflow"} cancellation: ${errorMessage(error)}`,
        });
      }
      return;
    }
    if (nodeId) {
      this.update({
        error:
          "Branch cancellation requires an accepted Chat-owned workflow. Use Stop entire workflow to stop this request.",
      });
      return;
    }
    if (this.turnId && this.stream.getSnapshot().state.turnId === this.turnId)
      void this.stream.stop().catch(() => {});
  };
  private acceptRemote(record: CanvasResource<CanvasRunState>) {
    const value = record.value;
    const running = ["queued", "running", "cancelling"].includes(value.status);
    this.remoteId = running ? record.id : null;
    this.update({
      running,
      remoteStatus: value.status,
      completed: value.completed,
      total: value.total,
      steps: value.steps,
      active: running
        ? value.steps
            .filter((step) => ["running", "starting"].includes(step.status))
            .map((step) => step.node_id)
        : [],
      current: running
        ? (value.steps.find((step) => ["running", "starting"].includes(step.status))?.node_id ??
          value.steps.find((step) => step.status === "pending")?.node_id ??
          null)
        : null,
      error: value.error || null,
    });
    if (this.remoteTimer) clearTimeout(this.remoteTimer);
    this.remoteTimer = null;
    if (running) {
      this.remoteRelease ??= this.stream.retain();
      this.remoteTimer = setTimeout(() => void this.syncRemote(), 1500);
    } else {
      this.remoteRelease?.();
      this.remoteRelease = null;
    }
  }
  syncRemote = async () => {
    const store = this.stream.canvas;
    if (
      !store.getSnapshot().serverRuns ||
      store.getSnapshot().role !== "owner" ||
      this.remoteSubmitting ||
      this.controller ||
      this.remoteSyncing
    )
      return;
    this.remoteSyncing = true;
    const epoch = this.remoteEpoch;
    try {
      const result = await api.canvasRuns(this.stream.id);
      const record =
        result.items.find((item) =>
          ["queued", "running", "cancelling"].includes(item.value.status),
        ) ?? result.items[0];
      if (record && epoch === this.remoteEpoch) this.acceptRemote(record);
      if (!store.getSnapshot().live || record) await store.sync();
    } catch (error) {
      if (this.remoteId) {
        this.update({
          error: `Connection interrupted; the workflow remains on the server. ${errorMessage(error)}`,
        });
        this.remoteTimer = setTimeout(() => void this.syncRemote(), 3000);
      }
    } finally {
      this.remoteSyncing = false;
    }
  };
  retryIncomplete = async () => {
    if (this.state.running) return;
    const targets = this.state.steps
      .filter((step) => !["completed", "reused"].includes(step.status))
      .map((step) => step.node_id);
    if (targets.length) await this.run(targets);
  };
  private async runRemote(targets: string[], revision?: { nodeId: string; versionId: string }) {
    const store = this.stream.canvas;
    if (this.state.running || this.remoteSubmitting) return;
    if (store.getSnapshot().role !== "owner") {
      this.update({ error: "Only the conversation owner can execute model workflows." });
      return;
    }
    const session = this.stream.getSnapshot();
    if (session.state.turnId || session.sending || session.stopping) {
      this.update({ error: "Finish the active conversation turn before starting a workflow." });
      return;
    }
    this.controller = new AbortController();
    const signal = this.controller.signal;
    const deadline = canvasDeadline(signal, 30_000);
    this.remoteSubmitting = true;
    this.remoteEpoch++;
    this.update({
      running: true,
      remoteStatus: "queued",
      steps: [],
      completed: 0,
      total: targets.length,
      current: targets[0] ?? null,
      error: null,
    });
    try {
      await canvasRequest(store.flush(), deadline.signal);
      if (
        store.getSnapshot().dirty ||
        store.getSnapshot().error ||
        store.getSnapshot().conflicts.length
      )
        throw new Error("Save the canvas and resolve conflicts before running.");
      const request = api
        .runCanvas(this.stream.id, {
          request_id: crypto.randomUUID(),
          revision: store.getRevision(),
          node_ids: targets,
          ...(revision
            ? { revision_node: revision.nodeId, revision_version: revision.versionId }
            : {}),
        })
        .then((record) => {
          if (signal.aborted) void api.cancelCanvasRun(this.stream.id, record.id).catch(() => {});
          return record;
        });
      const record = await canvasRequest(request, deadline.signal);
      if (record.value.turn_id)
        this.stream.observeCanvasTurn(record.value.turn_id, record.value.total);
      this.acceptRemote(record);
    } catch (error) {
      this.update({
        running: false,
        current: null,
        error: signal.aborted
          ? "Workflow stopped. A late acceptance will receive a cancellation request."
          : errorMessage(error),
      });
    } finally {
      deadline.dispose();
      this.controller = null;
      this.remoteSubmitting = false;
    }
  }
  private waitForTurn(id: string, signal: AbortSignal): Promise<void> {
    const deadline = performance.now() + 15 * 60_000;
    return new Promise((resolve, reject) => {
      let unsubscribe = () => {};
      const timer = setInterval(check, 250);
      const cancel = () => {
        cleanup();
        reject(new DOMException("Workflow cancelled", "AbortError"));
      };
      function cleanup() {
        clearInterval(timer);
        unsubscribe();
        signal.removeEventListener("abort", cancel);
      }
      const stream = this.stream;
      function check() {
        if (signal.aborted) {
          cancel();
          return;
        }
        if (stream.turnEnded(id)) {
          cleanup();
          const outcome = stream.turnOutcome(id) ?? "completed";
          if (/cancel|error|fail|stop/i.test(outcome))
            reject(new Error(`The generation turn ended with status: ${outcome}`));
          else resolve();
        } else if (performance.now() >= deadline) {
          cleanup();
          reject(new Error("The generation step exceeded its 15 minute deadline."));
        }
      }
      unsubscribe = stream.subscribe(check);
      signal.addEventListener("abort", cancel, { once: true });
      check();
    });
  }
}
