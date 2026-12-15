import { msg } from "@/i18n";
import { ApiError } from "./api";
import { getToken } from "./auth";
import { type CanvasDocument, type CanvasResponse, canvasSchema, isCanvasRecord } from "./canvas";
import { applyDelta, type CanvasDelta } from "./canvas-operations";
import { mergeText, type TextStates } from "./canvas-text";
import type { Awareness, Peer, ServerMessage } from "./canvas-wire";

export interface Head {
  document: CanvasDocument;
  revision: string;
  seq: number;
  states: TextStates;
  epoch: string;
}
export interface LiveUpdate extends Head {
  board: CanvasResponse;
}
interface Hooks {
  head: () => Head;
  update: (next: LiveUpdate) => void;
  status: (connected: boolean) => void;
  denied: () => void;
}

export class CanvasLive {
  private socket?: WebSocket;
  private client = "";
  private active = false;
  private backoff = 500;
  private retry?: ReturnType<typeof setTimeout>;
  private timeout?: ReturnType<typeof setTimeout>;
  private pending?: {
    id: string;
    resolve: (head: LiveUpdate) => void;
    reject: (error: Error) => void;
  };
  private peers: Peer[] = [];
  private listeners = new Set<() => void>();
  private readonly owner = getToken();
  private latest?: LiveUpdate;
  private presence: Awareness | null = null;
  private sendTimer?: ReturnType<typeof setTimeout>;
  constructor(
    private readonly session: string,
    private readonly hooks: Hooks,
  ) {}
  subscribe = (listener: () => void) => {
    this.listeners.add(listener);
    return () => this.listeners.delete(listener);
  };
  getPeers = () => this.peers;
  private publish(peers: Peer[]) {
    this.peers = peers;
    for (const listener of this.listeners) listener();
  }
  private send(value: unknown) {
    const socket = this.socket;
    if (socket?.readyState !== 1 || getToken() !== this.owner) return false;
    socket.send(JSON.stringify(value));
    return true;
  }
  awareness = (value: Awareness | null) => {
    this.presence = value;
    if (!this.active || this.sendTimer) return;
    this.sendTimer = setTimeout(() => {
      this.sendTimer = undefined;
      if (this.active) this.send({ type: "presence", value: this.presence });
    }, 50);
  };
  start = () => {
    if (!this.owner || getToken() !== this.owner || this.socket || typeof WebSocket === "undefined")
      return;
    let socket: WebSocket;
    try {
      const base = (import.meta.env.VITE_API_BASE ?? "").replace(/\/$/, "");
      const url = new URL(`${base}/api/canvas/live`, location.href);
      url.protocol = url.protocol === "https:" ? "wss:" : "ws:";
      socket = new WebSocket(url);
    } catch {
      // A restrictive browser policy can still allow the ordinary HTTP API.
      return;
    }
    this.socket = socket;
    this.timeout = setTimeout(() => socket.close(), 10000);
    socket.onopen = () => {
      if (this.socket !== socket) return;
      const head = this.hooks.head();
      this.latest = { ...head, board: { nodes: [] } };
      if (
        !this.send({
          type: "join",
          session: this.session,
          token: this.owner,
          revision: head.revision,
          seq: head.seq,
          epoch: head.epoch,
        })
      )
        socket.close();
    };
    socket.onmessage = (event) => {
      if (this.socket !== socket || getToken() !== this.owner) {
        socket.close();
        return;
      }
      try {
        this.receive(JSON.parse(event.data));
      } catch {
        socket.close();
      }
    };
    socket.onclose = (event) => {
      if (this.socket !== socket) return;
      this.disconnect();
      if (event.code === 4403) this.hooks.denied();
      if (getToken() !== this.owner) return;
      this.retry = setTimeout(this.start, this.backoff + Math.random() * 200);
      this.backoff = Math.min(15000, this.backoff * 2);
    };
  };
  private disconnect() {
    this.socket = undefined;
    this.active = false;
    this.latest = undefined;
    clearTimeout(this.timeout);
    clearTimeout(this.sendTimer);
    this.sendTimer = undefined;
    this.pending?.reject(new ApiError(503, msg("canvas.liveConnectionInterrupted")));
    this.pending = undefined;
    this.publish([]);
    this.hooks.status(false);
  }
  stop = () => {
    clearTimeout(this.retry);
    this.socket?.close();
    this.disconnect();
  };
  private receive(message: ServerMessage) {
    const head = this.latest;
    if (!head) return;
    switch (message.type) {
      case "peer":
        this.publish([...this.peers.filter((peer) => peer.id !== message.peer.id), message.peer]);
        return;
      case "left":
        this.publish(this.peers.filter((peer) => peer.id !== message.id));
        return;
      case "rejected":
        if (this.pending?.id === message.id) {
          clearTimeout(this.timeout);
          this.pending.reject(new ApiError(message.status, msg("canvas.canvasEditRejected")));
          this.pending = undefined;
        }
        return;
      case "commit": {
        if (head.seq + 1 !== message.seq || head.revision !== message.base)
          throw new Error(msg("canvas.missingOperation"));
        const next = applyDelta(head.document, message.delta);
        const merged = mergeText(head.document, next, message.updates, head.states);
        if (JSON.stringify(merged.document) !== JSON.stringify(next))
          throw new Error(msg("canvas.mismatchedTextCheckpoint"));
        Object.assign(head, {
          seq: message.seq,
          revision: message.revision,
          document: next,
          states: merged.states,
        });
        break;
      }
      case "meta":
        Object.assign(head.board, message.meta);
        break;
      case "snapshot": {
        this.client = message.client;
        const record = message.board.nodes.find(isCanvasRecord);
        if (!record?.revision) throw new Error(msg("canvas.invalidSnapshot"));
        Object.assign(head, {
          board: message.board,
          document: canvasSchema.parse(record.meta),
          revision: record.revision,
          states: message.states,
          epoch: message.epoch,
          seq: message.board.seq,
        });
        break;
      }
      case "ready":
        this.client = message.client;
        if (head.revision !== message.revision || head.seq !== message.meta.seq)
          throw new Error(msg("canvas.invalidCursor"));
        head.epoch = message.epoch;
        if (message.states) head.states = message.states;
        Object.assign(head.board, message.meta);
        break;
      default:
        throw new Error(msg("canvas.unknownLiveMessage"));
    }
    if (!this.active) {
      if (message.type !== "ready" && message.type !== "snapshot") return;
      this.active = true;
      this.backoff = 500;
      clearTimeout(this.timeout);
      this.hooks.status(true);
      this.awareness(this.presence);
    }
    head.board = {
      ...head.board,
      seq: head.seq,
      nodes: [
        {
          id: head.board.nodes[0]?.id ?? "board",
          revision: head.revision,
          meta: head.document,
          updated_at: Date.now(),
        },
      ],
    };
    const current = { ...head };
    if (
      message.type === "commit" &&
      message.sender === this.client &&
      message.id === this.pending?.id
    ) {
      clearTimeout(this.timeout);
      this.pending.resolve(current);
      this.pending = undefined;
    } else this.hooks.update(current);
  }
  edit(id: string, base: string, seq: number, delta: CanvasDelta) {
    return new Promise<LiveUpdate>((resolve, reject) => {
      if (!this.active || this.pending || !this.send({ type: "edit", id, base, seq, delta })) {
        reject(new ApiError(503, msg("canvas.canvasDisconnected")));
        return;
      }
      this.pending = { id, resolve, reject };
      this.timeout = setTimeout(() => this.socket?.close(), 12000);
    });
  }
}
