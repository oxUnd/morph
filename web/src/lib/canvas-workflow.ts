import { msg } from "@/i18n";
import { api, errorMessage, isApiError } from "./api";
import { type CanvasDocument, type CanvasItem, canvasFile } from "./canvas";
import {
  currentVersion,
  generationVersions,
  recordVersions,
  sameCanvasFile,
  versionFile,
} from "./canvas-creative";
import { canvasDeadline, canvasRequest } from "./canvas-request";
import { type CanvasResource, type CanvasRunState, canRetryCanvasStep } from "./canvas-resources";
import { canvasSelectionContext } from "./canvas-selection";
import { editFiles, taskInputs, taskOf, workflowOrder } from "./canvas-tasks";
import type { ManagedFile } from "./files";
import type { SessionStream } from "./session-streams";

type Generation = Extract<CanvasItem, { kind: "generation" }>;

export async function workflowFingerprint(document: CanvasDocument, id: string): Promise<string> {
  function input(id: string, active: Set<string>, includeOutput = false): unknown {
    if (active.has(id)) throw new Error(msg("canvas.workflowConnectionsContainACycle"));
    const item = document.items.find((item) => item.id === id);
    if (!item) throw new Error(msg("canvas.aWorkflowInputWasRemoved"));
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
  startedAt?: number;
  finishedAt?: number;
  workflowTurn?: string;
  taskTurn?: string;
  remoteStatus?: CanvasRunState["status"];
  unconfirmedId?: string;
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
  private settledRun?: { id: string; revision: string };
  private failedRun?: CanvasResource<CanvasRunState>;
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
    if (patch.running && !this.state.running) {
      patch.startedAt = performance.now();
      patch.finishedAt = undefined;
      patch.unconfirmedId = undefined;
    }
    if (patch.running === false) {
      patch.queues = {};
      patch.workflowTurn = undefined;
      if (this.state.running) patch.finishedAt = performance.now();
    }
    this.state = { ...this.state, ...patch };
    for (const listener of this.listeners) listener();
  }
  private node(id: string): Generation {
    const item = this.stream.canvas.getSnapshot().document.items.find((item) => item.id === id);
    if (item?.kind !== "generation")
      throw new Error(msg("canvas.aWorkflowNodeWasRemovedDuringExecution"));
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
        error: msg("canvas.runEachTaskSeparatelyUsingItsSavedInputs"),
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
      this.update({ error: msg("canvas.onlyTheConversationOwnerCanExecuteModelWorkflows") });
      return;
    }
    if (session.state.turnId || session.sending || session.stopping) {
      this.update({ error: msg("canvas.finishTheActiveConversationTurnBeforeStartingA") });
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
      this.update({ error: msg("canvas.chooseAnAvailableResultBeforeRevisingIt") });
      return;
    }
    const order = workflowOrder(document, targets);
    if (!order.length) {
      this.update({ error: msg("canvas.selectAGenerationNodeOrAddOneFirst") });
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
        if (task !== !!operation)
          throw new Error(msg("canvas.theTaskChangedReviewItsInputsAndRetry"));
        if (
          node.settings?.model ||
          node.settings?.model_key ||
          node.settings?.style ||
          node.settings?.seed !== undefined ||
          (node.settings?.count ?? 1) > 1 ||
          (!operation && node.settings?.operation && node.settings.operation !== "generate")
        )
          throw new Error(msg("canvas.updateTheCanvasServerToUseStructuredModel"));
        if (!node.prompt.trim())
          throw new Error(msg("canvas.enterAPromptBeforeRunningThisGenerationNode"));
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
        if (node.locked) throw new Error(msg("canvas.unlockThisCreationStepBeforeRunningIt"));
        if (generationVersions(store.getSnapshot().document, node).length >= 300)
          throw new Error(msg("canvas.thisStepReachedIts300VersionLimitCreate"));
        this.update({ current: id });
        if (!operation)
          this.patch(id, { status: "running", error: undefined, run_turn_id: undefined });
        await canvasRequest(store.flush(), stepSignal);
        signal.throwIfAborted();
        if (store.getSnapshot().dirty || store.getSnapshot().error)
          throw new Error(msg("canvas.saveTheCanvasAndResolveSynchronizationConflictsBefore"));
        const current = store.getSnapshot().document;
        if (operation) {
          if (
            store.getSnapshot().conflicts.length ||
            store.getSnapshot().role !== "owner" ||
            this.node(id).locked ||
            (await workflowFingerprint(current, id)) !== fingerprint
          )
            throw new Error(msg("canvas.taskInputsChangedReviewAndRunAgain"));
          stepSignal.throwIfAborted();
          if (operation !== "agent") {
            const files = editFiles(current, node, operation);
            const output = await canvasRequest(
              api.processMedia(this.stream.id, node.settings ?? {}, files, stepSignal),
              stepSignal,
            );
            if (!output.mime.startsWith(`${node.modality}/`))
              throw new Error(msg("canvas.unexpectedProcessedFileType"));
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
              throw new Error(msg("canvas.aConnectedStepSSelectedResultWasRemoved"));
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
        if (files.length > 16) throw new Error(msg("canvas.aGenerationNodeCanHaveUpTo16"));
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
        if (!this.turnId) throw new Error(msg("canvas.theWorkflowTurnWasNotAccepted"));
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
            throw new Error(msg("canvas.noResponseWasReturnedCheckChatBeforeRetrying"));
          await this.finishTask(
            node,
            fingerprint,
            outputs,
            final || msg("canvas.filesSavedToTheCanvas"),
            stepSignal,
          );
          continue;
        }
        if (node.modality !== "text" && !outputs.length)
          throw new Error(msg("canvas.thisTurnProducedNoMatchingMediaFilesCheck"));
        if (node.modality === "text" && !final.trim())
          throw new Error(msg("canvas.thisTurnProducedNoFinalTextCheckThe"));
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
              ? msg("canvas.stoppedWaitingTheFileMayStillBeSaved")
              : msg("canvas.cancellationRequestedCompletedOutputsRemainInTheConversation")
            : errorMessage(error).slice(0, 2000),
        });
      this.update({
        error: cancelled
          ? local
            ? msg("canvas.stoppedWaitingCheckFilesBeforeRetrying")
            : msg("canvas.workflowStoppedCompletedEffectsAndFilesAreRetained")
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
      throw new Error(msg("canvas.taskChangedFilesRemainInTheSession"));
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
      throw new Error(store.getSnapshot().error || msg("canvas.couldNotSaveTheTaskResult"));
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
          error: msg("canvas.couldNotConfirmCancellation", {
            0: nodeId ? "branch" : "workflow",
            1: errorMessage(error),
          }),
        });
      }
      return;
    }
    if (nodeId) {
      this.update({
        error: msg("canvas.branchCancellationRequiresAnAcceptedChatOwnedWorkflow"),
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
    this.settledRun = running ? undefined : { id: record.id, revision: record.revision };
    this.failedRun = ["failed", "cancelled"].includes(value.status) ? record : undefined;
    this.update({
      running,
      unconfirmedId: undefined,
      remoteStatus: value.status,
      workflowTurn: value.turn_id,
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
      const record = this.remoteId
        ? await api.canvasRun(this.stream.id, this.remoteId)
        : await api
            .canvasRuns(this.stream.id)
            .then(
              ({ items }) =>
                items.find((item) =>
                  ["queued", "running", "cancelling"].includes(item.value.status),
                ) ??
                (this.state.unconfirmedId
                  ? items.find((item) => item.id === this.state.unconfirmedId)
                  : items[0]),
            );
      const changed =
        record &&
        (!record.revision ||
          record.id !== this.settledRun?.id ||
          record.revision !== this.settledRun.revision);
      if (epoch !== this.remoteEpoch) return;
      if (record && changed) this.acceptRemote(record);
      if (!store.getSnapshot().live || changed) await store.sync();
    } catch (error) {
      if (this.remoteId) {
        this.update({
          error: msg("canvas.connectionInterruptedTheWorkflowRemainsOnTheServer", {
            0: errorMessage(error),
          }),
        });
        this.remoteTimer = setTimeout(() => void this.syncRemote(), 3000);
      }
    } finally {
      this.remoteSyncing = false;
    }
  };
  retryIncomplete = async (nodeId?: string) => {
    if (this.state.running) return;
    const targets = this.state.steps
      .filter((step) => (!nodeId || nodeId === step.node_id) && canRetryCanvasStep(step))
      .map((step) => step.node_id);
    if (!targets.length) return;
    const prior = this.failedRun;
    if (!prior) return this.run(targets);
    const request = prior.value.request;
    const revision =
      request.revision_node && request.revision_version && targets.includes(request.revision_node)
        ? { nodeId: request.revision_node, versionId: request.revision_version }
        : undefined;
    await this.runRemote(targets, revision, prior.id);
  };
  private async runRemote(
    targets: string[],
    revision?: { nodeId: string; versionId: string },
    retryOf?: string,
  ) {
    const store = this.stream.canvas;
    if (this.state.running || this.remoteSubmitting) return;
    if (store.getSnapshot().role !== "owner") {
      this.update({ error: msg("canvas.onlyTheConversationOwnerCanExecuteModelWorkflows") });
      return;
    }
    const session = this.stream.getSnapshot();
    if (session.state.turnId || session.sending || session.stopping) {
      this.update({ error: msg("canvas.finishTheActiveConversationTurnBeforeStartingA") });
      return;
    }
    this.controller = new AbortController();
    const signal = this.controller.signal;
    const deadline = canvasDeadline(signal, 30_000);
    this.remoteSubmitting = true;
    this.settledRun = undefined;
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
        throw new Error(msg("canvas.saveTheCanvasAndResolveConflictsBeforeRunning"));
      const requestId = crypto.randomUUID();
      const transport = new AbortController();
      const cancelIfStopped = (record: CanvasResource<CanvasRunState>) => {
        if (signal.aborted) void api.cancelCanvasRun(this.stream.id, record.id).catch(() => {});
        return record;
      };
      const request = api
        .runCanvas(
          this.stream.id,
          {
            request_id: requestId,
            revision: store.getRevision(),
            node_ids: targets,
            ...(retryOf ? { retry_of: retryOf } : {}),
            ...(revision
              ? { revision_node: revision.nodeId, revision_version: revision.versionId }
              : {}),
          },
          transport.signal,
        )
        .then(cancelIfStopped);
      let record: CanvasResource<CanvasRunState>;
      try {
        record = await canvasRequest(request, deadline.signal);
      } catch (error) {
        // Explicit stops still need the late acceptance to cancel that exact run.
        if (
          signal.aborted ||
          (isApiError(error) && error.status >= 400 && error.status < 500 && error.status !== 408)
        )
          throw error;
        // A queued POST must not start after our deadline. If it already reached
        // Chat, recover the durable run by its original key without a second POST.
        transport.abort();
        this.update({ unconfirmedId: requestId });
        const lookup = api.canvasRun(this.stream.id, requestId, AbortSignal.timeout(5000));
        record = await canvasRequest(lookup.then(cancelIfStopped), signal);
      }
      if (record.value.turn_id && ["queued", "running", "cancelling"].includes(record.value.status))
        this.stream.observeCanvasTurn(record.value.turn_id, record.value.questions);
      this.acceptRemote(record);
    } catch (error) {
      this.update({
        running: false,
        current: null,
        unconfirmedId: signal.aborted ? undefined : this.state.unconfirmedId,
        error: signal.aborted
          ? msg("canvas.workflowStoppedALateAcceptanceWillReceiveA")
          : this.state.unconfirmedId
            ? msg("canvas.submissionCheckFailed")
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
        reject(new DOMException(msg("canvas.workflowCancelled"), "AbortError"));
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
            reject(new Error(msg("canvas.theGenerationTurnEndedWithStatus", { 0: outcome })));
          else resolve();
        } else if (performance.now() >= deadline) {
          cleanup();
          reject(new Error(msg("canvas.theGenerationStepExceededIts15MinuteDeadline")));
        }
      }
      unsubscribe = stream.subscribe(check);
      signal.addEventListener("abort", cancel, { once: true });
      check();
    });
  }
}
