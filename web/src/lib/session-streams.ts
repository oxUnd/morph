import { msg } from "@/i18n";
import { type CanvasQuestion, questionText } from "@/lib/canvas-question";
import { AgentStream, readAgentEvent } from "./agent-stream";
import { api, errorMessage } from "./api";
import { authHeaders, clearAuth } from "./auth";
import { sameCanvasFile } from "./canvas-creative";
import { CanvasStore } from "./canvas-store";
import { CanvasWorkflow } from "./canvas-workflow";
import { fileMentions } from "./file-mentions";
import { fileKey, type ManagedFile } from "./files";
import {
  canvasReference,
  type DraftResource,
  type InputResource,
  messageWithResources,
  resourceMentions,
} from "./input-resources";
import type { ActionRequest } from "./interactions";
import type { VideoClip } from "./media-selection";
import {
  AttachmentUploadError,
  type DraftFile,
  fileMessageDisplay,
  messageWithFiles,
} from "./message-files";
import { messageWithQuote, type QuotedReply } from "./quoted-reply";
import { parseSSEData, type SSEFrame, SSEParser } from "./sse";
import {
  createInitialStreamState,
  type StreamAction,
  type StreamState,
  streamReducer,
} from "./stream-reducer";
import { asRecord } from "./tool-output";
import {
  assetLimit,
  rawUploadLimit,
  UploadCancelled,
  UploadQueue,
  videoLimit,
} from "./upload-queue";

export interface SessionView {
  state: StreamState;
  draft: string;
  files: DraftFile[];
  resources?: DraftResource[];
  quote: QuotedReply | null;
  focusVersion: number;
  sending: boolean;
  uploading: number;
  stopping: boolean;
  actionBusy: string | null;
  error: string | null;
}
export interface SessionActivity {
  running: boolean;
  waiting: boolean;
  unread: boolean;
}

// Only Chat painting is paced. The store and workflow observers receive every
// event immediately, including while the browser throttles background timers.
const chatDeltaInterval = 60;

export class SessionStream {
  readonly canvas: CanvasStore;
  readonly canvasWorkflow: CanvasWorkflow;
  private agents = new Map<string, AgentStream>();
  private naming = false;
  getAgent = (id: string) => {
    let stream = this.agents.get(id);
    if (!stream) {
      stream = new AgentStream(this.id, id);
      this.agents.set(id, stream);
    }
    return stream;
  };
  private view: SessionView = {
    state: createInitialStreamState(),
    draft: "",
    files: [],
    resources: [],
    quote: null,
    focusVersion: 0,
    sending: false,
    uploading: 0,
    stopping: false,
    actionBusy: null,
    error: null,
  };
  private listeners = new Set<() => void>();
  private chatListeners = new Set<() => void>();
  private chatTimer?: ReturnType<typeof setTimeout>;
  private nextDelta = 0;
  private viewers = 0;
  private controller: AbortController | null = null;
  private reconnectTimer: ReturnType<typeof setTimeout> | null = null;
  private releaseTimer: ReturnType<typeof setTimeout> | null = null;
  private seen = new Set<number>();
  private ended = new Set<string>();
  private turnOutcomes = new Map<string, string>();
  private lastEventId = 0;
  private snapshotSequence = 0;
  private attempt = 0;
  private disposed = false;
  private unread = false;

  constructor(
    readonly id: string,
    private changed: (stream: SessionStream) => void,
    private refresh: (id: string) => void,
    private refreshFiles: (id: string) => void = () => {},
    readonly uploads = new UploadQueue(),
  ) {
    this.canvas = new CanvasStore(id);
    this.canvasWorkflow = new CanvasWorkflow(this);
  }

  getSnapshot = () => this.view;
  subscribe = (listener: () => void) => {
    this.listeners.add(listener);
    return () => this.listeners.delete(listener);
  };
  subscribeChat = (listener: () => void) => {
    this.chatListeners.add(listener);
    return () => {
      this.chatListeners.delete(listener);
      if (!this.chatListeners.size) this.cancelChatTimer();
    };
  };
  private cancelChatTimer() {
    clearTimeout(this.chatTimer);
    this.chatTimer = undefined;
    this.nextDelta = 0;
  }
  private notifyChat(delta: boolean) {
    if (!this.chatListeners.size) return;
    const remaining = this.nextDelta - performance.now();
    if (delta && remaining > 0) {
      this.chatTimer ??= setTimeout(() => this.flushChat(true), Math.ceil(remaining));
      return;
    }
    this.flushChat(delta);
  }
  private flushChat(delta: boolean) {
    this.cancelChatTimer();
    if (delta) this.nextDelta = performance.now() + chatDeltaInterval;
    for (const listener of this.chatListeners) listener();
  }
  activity = (): SessionActivity => ({
    running: !!this.view.state.turnId || this.view.sending,
    waiting: this.view.state.pending.length > 0,
    unread: this.unread,
  });

  private update(
    patch: Partial<SessionView>,
    change: "immediate" | "delta" | "cursor" = "immediate",
  ) {
    if (this.disposed) return;
    this.view = { ...this.view, ...patch };
    for (const listener of this.listeners) listener();
    if (change !== "cursor") this.notifyChat(change === "delta");
    this.changed(this);
  }
  private dispatch(action: StreamAction) {
    const previous = this.view.state;
    const state = streamReducer(previous, action);
    const cursorOnly = (Object.keys(state) as (keyof StreamState)[]).every(
      (key) => key === "lastEventId" || key === "seenEvents" || state[key] === previous[key],
    );
    const delta =
      action.type === "event" &&
      ["thought", "reasoning", "tool_stream"].includes(action.event.type);
    if (delta && state.items.length !== previous.items.length) this.nextDelta = 0;
    this.update({ state }, cursorOnly ? "cursor" : delta ? "delta" : "immediate");
  }
  setDraft = (draft: string) => this.update({ draft });
  quoteReply = (quote: QuotedReply) =>
    this.update({ quote, focusVersion: this.view.focusVersion + 1 });
  removeQuote = () => this.update({ quote: null });
  attach = (file: ManagedFile) => {
    if (file.type !== "file") return;
    const existing = this.view.files.some((item) => fileKey(item.file) === fileKey(file));
    if (!existing && this.view.files.length + this.view.uploading >= 16) {
      this.update({ error: msg("common.youCanAttachUpTo16FilesTo") });
      return;
    }
    this.update({
      files: existing ? this.view.files : [...this.view.files, { id: crypto.randomUUID(), file }],
      focusVersion: this.view.focusVersion + 1,
    });
    this.refreshFiles(this.id);
  };
  removeFile = (id: string) => {
    this.update({ files: this.view.files.filter((item) => item.id !== id) });
    this.refreshFiles(this.id);
  };
  attachResources = (resources: InputResource[]): boolean => {
    const current = new Map(
      (this.view.resources ?? []).map((entry) => [entry.resource.uri, entry]),
    );
    for (const resource of resources) {
      if (!current.has(resource.uri))
        current.set(resource.uri, { id: crypto.randomUUID(), resource });
    }
    const media = this.view.files.map(({ file }) => file);
    for (const { resource } of current.values()) {
      for (const file of resource.media ?? (resource.file ? [resource.file] : []))
        if (!media.some((other) => sameCanvasFile(file, other))) media.push(file);
    }
    if (media.length + this.view.uploading > 16) {
      this.update({
        error: msg("common.selectionExceedsTheMessageLimitOf16Files"),
      });
      return false;
    }
    if (current.size > 64) {
      this.update({ error: msg("common.youCanReferenceUpTo64ResourcesIn") });
      return false;
    }
    this.update({ resources: [...current.values()], focusVersion: this.view.focusVersion + 1 });
    return true;
  };
  removeResource = (id: string) =>
    this.update({ resources: (this.view.resources ?? []).filter((entry) => entry.id !== id) });
  clearError = () => this.update({ error: null });

  upload = async (files: File[], clip?: VideoClip) => {
    if (clip && files.length !== 1) throw new Error(msg("common.selectOneSourceVideoForAClip"));
    if (this.view.files.length + this.view.uploading + files.length > 16)
      throw new Error(msg("common.youCanAttachUpTo16FilesTo"));
    for (const file of files) {
      if (!clip && assetLimit(file) === videoLimit && file.size > videoLimit)
        throw new Error(msg("manager.videoLimit"));
      if (file.size > (clip ? rawUploadLimit : assetLimit(file)))
        throw new Error(`${file.name}: ${msg("canvas.uploadsAreLimitedTo64MiBPerFile")}`);
    }
    this.update({ uploading: this.view.uploading + files.length, error: null });
    let pending = files.length;
    try {
      for (const file of files) {
        let uploaded: ManagedFile;
        try {
          uploaded = clip
            ? await api.uploadFile(this.id, file, clip)
            : await this.uploads.asset(this.id, "chat", file);
        } catch (error) {
          if (!(error instanceof UploadCancelled)) throw error;
          pending -= 1;
          this.update({ uploading: this.view.uploading - 1 });
          continue;
        }
        pending -= 1;
        this.update({
          uploading: this.view.uploading - 1,
          files: [...this.view.files, { id: crypto.randomUUID(), file: uploaded }],
          focusVersion: this.view.focusVersion + 1,
        });
        this.refreshFiles(this.id);
      }
    } catch (error) {
      this.update({ error: errorMessage(error) });
      throw new AttachmentUploadError(errorMessage(error), files.slice(files.length - pending));
    } finally {
      this.update({ uploading: this.view.uploading - pending });
    }
  };

  retain = () => {
    this.viewers += 1;
    this.unread = false;
    if (this.releaseTimer) clearTimeout(this.releaseTimer);
    this.changed(this);
    if (!this.controller && !this.reconnectTimer) void this.connect();
    return () => {
      this.viewers = Math.max(0, this.viewers - 1);
      this.releaseTimer = setTimeout(() => this.closeIfIdle(), 100);
    };
  };

  private needsStream() {
    // Hidden, idle tabs must leave HTTP/1.1 connections free for API requests.
    return (
      (this.viewers > 0 && document.visibilityState !== "hidden") ||
      !!this.view.state.turnId ||
      this.view.sending ||
      this.naming
    );
  }
  private closeIfIdle() {
    if (!this.needsStream()) this.disconnect();
  }
  visibilityChanged() {
    if (!this.needsStream()) {
      this.disconnect();
    } else if (!this.controller && !this.reconnectTimer && !this.disposed) {
      this.dispatch({ type: "connection", connection: "reconnecting" });
      void this.connect();
    }
  }
  destroy = () => {
    this.disposed = true;
    this.disconnect();
    this.listeners.clear();
    this.cancelChatTimer();
    this.chatListeners.clear();
    for (const stream of this.agents.values()) stream.destroy();
    this.agents.clear();
  };

  disconnect = () => {
    this.controller?.abort();
    this.controller = null;
    if (this.reconnectTimer) clearTimeout(this.reconnectTimer);
    if (this.releaseTimer) clearTimeout(this.releaseTimer);
    this.reconnectTimer = null;
  };

  // This stream remains owned by the session while it works, even off screen.
  private async connect() {
    if (this.disposed || !this.needsStream()) return;
    const controller = new AbortController();
    this.controller = controller;
    try {
      const headers: Record<string, string> = {
        Accept: "text/event-stream",
        "Cache-Control": "no-cache",
        ...authHeaders(),
      };
      if (this.lastEventId) headers["Last-Event-ID"] = String(this.lastEventId);
      const base = (import.meta.env.VITE_API_BASE ?? "").replace(/\/$/, "");
      const response = await fetch(`${base}/api/sessions/${encodeURIComponent(this.id)}/events`, {
        headers,
        signal: controller.signal,
        cache: "no-store",
      });
      if (controller.signal.aborted) return;
      if (response.status === 401) {
        clearAuth();
        this.disconnect();
        return;
      }
      if (response.status === 404) {
        this.update({ error: msg("common.thisConversationIsNoLongerAvailable") });
        this.disconnect();
        return;
      }
      if (!response.ok || !response.body)
        throw new Error(msg("common.connectionFailed", { 0: response.status }));
      const reader = response.body.getReader();
      const decoder = new TextDecoder();
      const parser = new SSEParser();
      while (!controller.signal.aborted) {
        const { value, done } = await reader.read();
        if (controller.signal.aborted) return;
        if (done) break;
        for (const frame of parser.push(decoder.decode(value, { stream: true })))
          this.receive(frame);
      }
      if (controller.signal.aborted) return;
      for (const frame of parser.push(decoder.decode())) this.receive(frame);
      for (const frame of parser.flush()) this.receive(frame);
    } catch {
      if (controller.signal.aborted) return;
      this.dispatch({ type: "connection", connection: "offline" });
    }
    if (controller.signal.aborted) return;
    this.controller = null;
    if (!this.needsStream()) return;
    this.dispatch({ type: "connection", connection: "reconnecting" });
    const delay = Math.min(8000, 500 * 2 ** this.attempt++) + Math.random() * 250;
    this.reconnectTimer = setTimeout(() => {
      this.reconnectTimer = null;
      void this.connect();
    }, delay);
  }

  receive(frame: SSEFrame) {
    if (this.disposed) return;
    if (frame.id > 0) {
      if (this.seen.has(frame.id)) return;
      this.seen.add(frame.id);
      if (this.seen.size > 4096) this.seen.delete(this.seen.values().next().value as number);
      this.lastEventId = Math.max(this.lastEventId, frame.id);
    }
    const data = parseSSEData(frame.data);
    const record = data as {
      sequence?: number;
      resume_from?: number;
      turn_id?: string;
      status?: string;
      event?: { name?: string; phase?: string };
    } | null;
    if (frame.event === "snapshot") {
      for (const stream of this.agents.values()) stream.recover();
      this.snapshotSequence = record?.sequence ?? 0;
      if (!["running", "waiting", "queued", "cancelling"].includes(record?.status ?? "")) {
        this.update({ stopping: false });
      }
      this.refresh(this.id);
    } else if (record?.sequence && record.sequence <= this.snapshotSequence) return;
    if (frame.event === "runtime_event") {
      const event = readAgentEvent(record?.event);
      const agent = event?.data.agent_id;
      if (event && typeof agent === "string") this.agents.get(agent)?.receive(event);
      const details = { ...event?.data, ...asRecord(data) };
      if (
        event &&
        typeof details.agent_id === "string" &&
        typeof details.tool_call_id === "string" &&
        [
          "tool.queued",
          "tool.admitted",
          "tool.result",
          "tool.failed",
          "tool.cancelled",
          "tool.queue_timeout",
          "tool.queue_rejected",
        ].includes(event.name)
      ) {
        this.canvasWorkflow.toolQueue(
          details.agent_id,
          details.tool_call_id,
          event.name === "tool.queued" && typeof details.text === "string"
            ? details.text
            : undefined,
        );
      }
    }
    if (frame.event === "turn_end" && record?.turn_id) {
      this.ended.add(record.turn_id);
      this.turnOutcomes.set(record.turn_id, record.status ?? "completed");
      if (this.turnOutcomes.size > 4096)
        this.turnOutcomes.delete(this.turnOutcomes.keys().next().value as string);
      if (this.ended.size > 4096) this.ended.delete(this.ended.values().next().value as string);
      this.unread = !this.viewers;
      if (!this.view.state.turnId || this.view.state.turnId === record.turn_id)
        this.update({ stopping: false });
      this.refresh(this.id);
    }
    this.dispatch({
      type: "event",
      eventId: frame.id,
      event: { id: frame.id, type: frame.event, data },
    });
    const result = asRecord(asRecord(data).result);
    if (frame.event === "canvas.updated" && this.canvas.getSnapshot().ready)
      void this.canvas.sync();
    if (frame.event === "canvas.run.updated" && this.canvas.getSnapshot().ready)
      void this.canvasWorkflow.syncRemote();
    const hasFiles = [result, asRecord(result.data)].some(
      (source) => Array.isArray(source.artifacts) && source.artifacts.length > 0,
    );
    if (
      ["artifact_ready", "final"].includes(frame.event) ||
      (frame.event === "tool_result" && hasFiles)
    )
      this.refreshFiles(this.id);
    if (frame.event === "ready") {
      this.attempt = 0;
      this.lastEventId = Math.max(this.lastEventId, record?.resume_from ?? 0);
      this.closeIfIdle();
    }
    if (
      frame.event === "runtime_event" &&
      ["react.user.steer", "react.agent.mail"].includes(record?.event?.name ?? "")
    )
      this.refresh(this.id);
    if (frame.event === "runtime_event" && record?.event?.name === "session.title") {
      this.naming = record.event.phase === "begin";
      if (!this.naming) {
        this.refresh(this.id);
        this.closeIfIdle();
      }
    }
    if (frame.event === "turn_end") this.closeIfIdle();
  }

  sendPrompt = async (text: string) => {
    await this.submitPrompt(text, true);
  };
  turnEnded = (id: string) => this.ended.has(id);
  turnOutcome = (id: string) => this.turnOutcomes.get(id);
  observeCanvasTurn = (turnId: string, questions?: CanvasQuestion[]) => {
    if (this.ended.has(turnId)) return;
    const text = questionText(questions, msg("chat.canvasOrigin"));
    if (!this.view.state.items.some((item) => item.kind === "user" && item.turnId === turnId)) {
      const id = `canvas-${turnId}`;
      this.dispatch({ type: "user", id, text, questions });
      this.dispatch({ type: "accepted", id, turnId, feedback: false });
    }
    if (!this.view.state.turnId)
      this.dispatch({
        type: "event",
        eventId: 0,
        event: {
          id: 0,
          type: "turn_start",
          data: { turn_id: turnId },
        },
      });
    if (!this.controller && !this.reconnectTimer) void this.connect();
    this.refresh(this.id);
  };
  submitCanvasPrompt = async (text: string, files: ManagedFile[]) => {
    if (this.view.state.turnId || this.view.sending || this.view.stopping)
      throw new Error(msg("common.aConversationTurnIsAlreadyRunning"));
    return this.submitPrompt(text, false, files);
  };

  submitCanvasIntent = async (text: string, references: InputResource[]) => {
    if (this.view.state.turnId || this.view.sending || this.view.stopping)
      throw new Error(msg("common.aConversationTurnIsAlreadyRunning"));
    const turn = await this.submitPrompt(text, false, undefined, references);
    if (!turn) throw new Error(this.view.error || msg("canvas.theWorkflowTurnWasNotAccepted"));
    return turn;
  };

  retryGeneration = async (file: ManagedFile) => {
    const prompt = file.generation?.prompt;
    if (!prompt?.trim()) throw new Error(msg("files.theGenerationPromptIsUnavailableForThisFile"));
    if (this.view.state.turnId || this.view.sending || this.view.stopping)
      throw new Error(msg("common.waitForTheCurrentTurnToFinishBefore"));
    const kind = /^(image|video|audio)\//.exec(file.mime)?.[1] ?? "file";
    await this.submitPrompt(
      `Generate a new ${kind} using this generation prompt:\n\n${prompt}`,
      false,
    );
  };

  private submitPrompt = async (
    text: string,
    useDraft: boolean,
    canvasFiles?: ManagedFile[],
    intent?: InputResource[],
  ) => {
    const selected = useDraft ? this.view.files : [];
    const selectedResources = useDraft
      ? (this.view.resources ?? [])
      : (intent ?? []).map((resource) => ({ id: resource.uri, resource }));
    const quote = useDraft ? this.view.quote : null;
    const prompt = messageWithResources(
      messageWithFiles(messageWithQuote(text, quote), selected),
      selectedResources,
    );
    if (!prompt || this.view.sending || this.view.stopping || (useDraft && this.view.uploading))
      return;
    const attachments = useDraft
      ? [
          ...new Map(
            [
              ...selected.map(({ file }) => ({ root: file.root, path: file.path })),
              ...fileMentions(text).map(({ reference }) => reference),
            ].map((file) => [fileKey(file), file]),
          ).values(),
        ]
      : (canvasFiles ?? []).map(({ root, path }) => ({ root, path }));
    if (attachments.length > 16) {
      this.update({ error: msg("common.youCanAttachOrMentionUpTo16") });
      return;
    }
    const resources =
      useDraft || intent
        ? [
            ...new Map(
              [
                ...selectedResources.map(({ resource }) => ({ uri: resource.uri })),
                ...resourceMentions(text, this.id)
                  .filter((entry) => !fileMentions(text).some((file) => file.start === entry.start))
                  .map(({ resource }) => ({ uri: resource.uri })),
              ].map((resource) => [resource.uri, resource]),
            ).values(),
          ]
        : [];
    if (resources.length > 64) {
      this.update({ error: msg("common.youCanReferenceUpTo64ResourcesIn") });
      return;
    }
    if (
      (intent || resources.some(({ uri }) => canvasReference(uri, this.id)?.session === this.id)) &&
      this.canvas.getSnapshot().dirty
    ) {
      await this.canvas.flush();
      if (this.canvas.getSnapshot().dirty || this.canvas.getSnapshot().error) {
        this.update({ error: msg("common.saveTheCanvasSuccessfullyBeforeSendingItsReferences") });
        return;
      }
    }
    // A save can yield to a normal Chat submission. Never turn a creation into feedback.
    if (intent && (this.view.state.turnId || this.view.sending || this.view.stopping))
      throw new Error(msg("common.aConversationTurnIsAlreadyRunning"));
    const turnId = this.view.state.turnId;
    const id = crypto.randomUUID();
    this.update({ sending: true, error: null });
    let acceptedTurnId: string | undefined;
    this.dispatch({
      type: "user",
      text: canvasFiles ? fileMessageDisplay(prompt) : prompt,
      id,
      turnId,
    });
    try {
      if (turnId) {
        await api.postAction(this.id, "prompt", {
          turn_id: turnId,
          text: prompt,
          expedite: false,
          ...(attachments.length ? { attachments } : {}),
          ...(resources.length ? { resources } : {}),
        });
        this.dispatch({
          type: "accepted",
          id,
          turnId,
          feedback: true,
          finished: this.ended.has(turnId),
        });
      } else {
        let titleInput = text;
        for (const mention of [...resourceMentions(text, this.id)].reverse())
          titleInput =
            titleInput.slice(0, mention.start) + mention.name + titleInput.slice(mention.end);
        const accepted = intent
          ? await api.sendTurn(this.id, prompt, attachments, titleInput.trim(), resources, true)
          : resources.length
            ? await api.sendTurn(
                this.id,
                prompt,
                attachments,
                [titleInput.trim(), ...selectedResources.map(({ resource }) => resource.name)]
                  .filter(Boolean)
                  .join("\n\n"),
                resources,
              )
            : attachments.length
              ? await api.sendTurn(this.id, prompt, attachments)
              : await api.sendTurn(this.id, prompt);
        acceptedTurnId = accepted.turn_id;
        this.dispatch({ type: "accepted", id, turnId: accepted.turn_id, feedback: false });
        if (!this.ended.has(accepted.turn_id) && !this.view.state.turnId) {
          this.dispatch({
            type: "event",
            eventId: 0,
            event: { id: 0, type: "turn_start", data: accepted },
          });
        }
      }
      this.refresh(this.id);
      if (useDraft && this.view.quote === quote) this.update({ quote: null });
      // Clear only the submitted draft; preserve any edits made during the request.
      if (useDraft && this.view.draft.trim() === text.trim()) {
        const submitted = new Set(selected.map((item) => item.id));
        this.update({
          draft: "",
          files: this.view.files.filter((item) => !submitted.has(item.id)),
          resources: (this.view.resources ?? []).filter(
            (entry) => !selectedResources.some((submitted) => entry.id === submitted.id),
          ),
        });
      }
      if (!this.controller && !this.reconnectTimer) void this.connect();
      return acceptedTurnId;
    } catch (error) {
      this.dispatch({ type: "remove_user", id });
      this.update({ error: errorMessage(error) });
      throw error;
    } finally {
      this.update({ sending: false });
      this.closeIfIdle();
    }
  };

  stop = async () => {
    const turnId = this.view.state.turnId;
    if (!turnId || this.view.stopping) return;
    this.update({ stopping: true, error: null });
    try {
      await api.postAction(this.id, "cancel", { turn_id: turnId });
    } catch (error) {
      this.update({ stopping: false, error: errorMessage(error) });
    }
  };

  respond = async (interactionId: string, action: ActionRequest) => {
    this.update({ actionBusy: interactionId, error: null });
    try {
      const pending = this.view.state.pending.find((item) => item.id === interactionId);
      await api.postAction(this.id, action.type, {
        ...action.payload,
        ...(pending?.turnId ? { turn_id: pending.turnId } : {}),
      });
      this.dispatch({ type: "resolve", id: interactionId });
    } catch (error) {
      this.update({ error: errorMessage(error) });
      throw error;
    } finally {
      this.update({ actionBusy: null });
    }
  };
}

export class SessionStreams {
  readonly uploads = new UploadQueue();
  private streams = new Map<string, SessionStream>();
  private listeners = new Set<() => void>();
  private overview: Record<string, SessionActivity> = {};
  constructor(
    private refresh: (id: string) => void,
    private refreshFiles: (id: string) => void = () => {},
  ) {}
  get = (id: string) => {
    let stream = this.streams.get(id);
    if (!stream) {
      stream = new SessionStream(id, this.changed, this.refresh, this.refreshFiles, this.uploads);
      this.streams.set(id, stream);
    }
    return stream;
  };
  private changed = (stream: SessionStream) => {
    const activity = stream.activity();
    const previous = this.overview[stream.id];
    if (
      previous &&
      Object.keys(activity).every(
        (key) => previous[key as keyof SessionActivity] === activity[key as keyof SessionActivity],
      )
    )
      return;
    this.overview = { ...this.overview, [stream.id]: activity };
    for (const listener of this.listeners) listener();
  };
  subscribe = (listener: () => void) => {
    this.listeners.add(listener);
    return () => this.listeners.delete(listener);
  };
  getSnapshot = () => this.overview;
  visibilityChanged = () => {
    for (const stream of this.streams.values()) stream.visibilityChanged();
  };
  forget = (id: string) => {
    this.uploads.forget(id);
    this.streams.get(id)?.destroy();
    this.streams.delete(id);
    const next = { ...this.overview };
    delete next[id];
    this.overview = next;
    for (const listener of this.listeners) listener();
  };
  dispose = () => {
    this.uploads.forget();
    for (const stream of this.streams.values()) stream.destroy();
  };
}
