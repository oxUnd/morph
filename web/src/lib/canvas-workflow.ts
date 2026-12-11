import { api, errorMessage } from "./api";
import { bounds, CANVAS_LIMIT, type CanvasDocument, type CanvasItem, canvasFile } from "./canvas";
import { workflowOrder } from "./canvas-document";
import { fileKey } from "./files";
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
            outputs: item.output_ids?.map((id) => {
              const output = document.items.find((output) => output.id === id);
              return output?.kind === "file" ? output.file : undefined;
            }),
          }
        : {}),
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
  running: boolean;
  completed: number;
  total: number;
  current: string | null;
  error: string | null;
}

export class CanvasWorkflow {
  private state: WorkflowSnapshot = {
    running: false,
    completed: 0,
    total: 0,
    current: null,
    error: null,
  };
  private listeners = new Set<() => void>();
  private controller: AbortController | null = null;
  private turnId: string | null = null;
  constructor(private stream: SessionStream) {}
  getSnapshot = () => this.state;
  subscribe = (listener: () => void) => {
    this.listeners.add(listener);
    return () => this.listeners.delete(listener);
  };
  private update(patch: Partial<WorkflowSnapshot>) {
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
  run = async (targets: string[]) => {
    if (this.state.running) return;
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
    const order = workflowOrder(document, targets);
    if (!order.length) {
      this.update({ error: "Select a generation node, or add one first." });
      return;
    }
    this.controller = new AbortController();
    const signal = this.controller.signal;
    const release = this.stream.retain();
    this.update({ running: true, completed: 0, total: order.length, error: null });
    try {
      for (const id of order) {
        signal.throwIfAborted();
        const node = this.node(id);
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
        this.update({ current: id });
        this.patch(id, { status: "running", error: undefined, run_turn_id: undefined });
        await store.flush();
        signal.throwIfAborted();
        if (store.getSnapshot().dirty || store.getSnapshot().error)
          throw new Error("Save the canvas and resolve synchronization conflicts before running.");
        const current = store.getSnapshot().document;
        const inputs = (current.edges ?? [])
          .filter((edge) => edge.target === id)
          .map((edge) => current.items.find((item) => item.id === edge.source))
          .filter((item): item is CanvasItem => !!item);
        const references = inputs.flatMap((item) =>
          item.kind === "file"
            ? [item.file]
            : item.kind === "generation"
              ? current.items.flatMap((output) =>
                  output.kind === "file" && item.output_ids?.includes(output.id)
                    ? [output.file]
                    : [],
                )
              : [],
        );
        const files = [...new Map(references.map((file) => [fileKey(file), file])).values()];
        if (files.length > 16)
          throw new Error("A generation node can have up to 16 reference files.");
        const text = inputs.flatMap((item) =>
          item.kind === "note"
            ? [item.text]
            : item.kind === "generation" && item.output_text
              ? [item.output_text]
              : [],
        );
        const prompt = [
          `Run this ${node.modality} generation step using the configured ${node.modality} model and normal tool permissions.`,
          `Requested result:\n${node.prompt}`,
          node.settings?.size ? `Requested size: ${node.settings.size}` : "",
          node.settings?.duration ? `Requested duration: ${node.settings.duration} seconds.` : "",
          text.length ? `Connected input text:\n${text.join("\n\n")}` : "",
          "Return the generated content or files. Keep original reference files unchanged.",
        ]
          .filter(Boolean)
          .join("\n\n");
        this.turnId = (await this.stream.submitCanvasPrompt(prompt, files)) ?? null;
        if (!this.turnId) throw new Error("The workflow turn was not accepted.");
        this.patch(id, { run_turn_id: this.turnId });
        await this.waitForTurn(this.turnId, signal);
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
          const response = await api.listArtifacts(this.stream.id, offset, signal);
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
          if (node.modality !== "text" && !artifact.mime.startsWith(`${node.modality}/`)) continue;
          outputs.push(
            await api.fileMeta(this.stream.id, { path: "", artifact: artifact.id }, signal),
          );
        }
        const latest = store.getSnapshot().document.items;
        const origin = bounds(latest);
        if (latest.length + outputs.length > CANVAS_LIMIT)
          throw new Error(
            "Canvas item limit reached. Generated files remain available in the conversation.",
          );
        const added: CanvasItem[] = outputs.map((file, index) => ({
          id: crypto.randomUUID(),
          kind: "file",
          file: canvasFile(file),
          provenance: { parent_id: id, turn_id: turnId, prompt: node.prompt },
          x: Math.min(100_000, (origin ? origin.x + origin.width + 48 : 0) + (index % 3) * 312),
          y: node.y + Math.floor(index / 3) * 272,
          width: 280,
          height: 240,
        }));
        if (node.modality !== "text" && !added.length)
          throw new Error(
            "This turn produced no matching media files. Check the conversation for model or tool errors.",
          );
        if (node.modality === "text" && !final.trim())
          throw new Error(
            "This turn produced no final text. Check the conversation before retrying.",
          );
        store.edit([...latest, ...added]);
        this.patch(id, {
          status:
            (await workflowFingerprint(store.getSnapshot().document, id)) === fingerprint
              ? "completed"
              : "stale",
          fingerprint,
          output_ids: added.map((item) => item.id),
          output_text: final.slice(0, 80_000),
        });
        await store.flush();
        this.update({ completed: this.state.completed + 1 });
        this.turnId = null;
      }
    } catch (error) {
      const cancelled = signal.aborted;
      if (this.state.current)
        this.patch(this.state.current, {
          status: cancelled ? "cancelled" : "failed",
          error: cancelled
            ? "Cancellation requested; completed outputs remain in the conversation."
            : errorMessage(error).slice(0, 2000),
        });
      this.update({
        error: cancelled
          ? "Workflow stopped. Completed effects and files are retained."
          : errorMessage(error),
      });
      if (this.turnId && this.stream.getSnapshot().state.turnId === this.turnId)
        await this.stream.stop();
    } finally {
      this.controller = null;
      this.turnId = null;
      this.update({ running: false, current: null });
      release();
      await store.flush();
    }
  };
  cancel = async () => {
    this.controller?.abort();
    if (this.turnId && this.stream.getSnapshot().state.turnId === this.turnId)
      await this.stream.stop();
  };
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
