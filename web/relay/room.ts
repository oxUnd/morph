import { randomUUID } from "node:crypto";
import type { WebSocket } from "ws";
import type { z } from "zod";
import {
  type CanvasDocument,
  type CanvasResponse,
  canvasSchema,
  isCanvasRecord,
} from "../src/lib/canvas";
import { applyDelta, diffCanvas } from "../src/lib/canvas-operations";
import { diffText, type TextStates } from "../src/lib/canvas-text";
import type {
  Awareness,
  Commit,
  editRequest,
  hello,
  Peer,
  ServerMessage,
} from "../src/lib/canvas-wire";

type Join = z.infer<typeof hello>;
type Edit = z.infer<typeof editRequest>;
interface Journal {
  seq: number;
  revision: string;
  role: NonNullable<CanvasResponse["role"]>;
  username: string;
  reset: boolean;
  items: { seq: number; id: string; revision: string; base_revision: string }[];
}

class Failure extends Error {
  constructor(readonly status: number) {
    super("Canvas request failed");
  }
}

export class Client {
  readonly id = randomUUID();
  username = "";
  role: CanvasResponse["role"];
  meta = "";
  presence?: Peer;
  checked = 0;
  constructor(
    readonly socket: WebSocket,
    readonly join: Join,
    private readonly origin: string,
  ) {}
  send(message: ServerMessage) {
    if (this.socket.readyState !== 1) return;
    if (this.socket.bufferedAmount > 8 * 1024 * 1024) {
      this.socket.close(1013);
      return;
    }
    this.socket.send(JSON.stringify(message));
  }
  async request<T>(suffix = "", body?: unknown, revision?: string): Promise<T> {
    const response = await fetch(`${this.origin}/api/canvas/${this.join.session}${suffix}`, {
      method: body ? "PUT" : "GET",
      signal: AbortSignal.timeout(8000),
      redirect: "error",
      headers: {
        Authorization: `Bearer ${this.join.token}`,
        ...(revision ? { "If-Match": revision, "Content-Type": "application/json" } : {}),
      },
      body: body ? JSON.stringify(body) : undefined,
    });
    if (!response.ok) {
      await response.body?.cancel();
      throw new Failure(response.status);
    }
    return response.json() as Promise<T>;
  }
  async check(after: number) {
    const info = await this.request<Journal>(`/operations?after=${after}`);
    if (!info.username || !info.role) throw new Failure(403);
    this.username = info.username;

    this.checked = Date.now();
    return info;
  }
  fail(error: unknown) {
    this.socket.close(
      error instanceof Failure && [401, 403, 404].includes(error.status) ? 4403 : 1011,
    );
  }
}

// The relay caches only confirmed writes. FastCGI owns authorization, revision
// checks, the sequence, history and the durable materialized snapshot.
export class Room {
  private readonly clients = new Set<Client>();
  private chain = Promise.resolve();
  private document?: CanvasDocument;
  private revision = "";
  private seq = 0;
  private epoch: string = randomUUID();
  private states: TextStates = {};
  private log: { commit: Commit; bytes: number }[] = [];
  private bytes = 0;
  private timer?: ReturnType<typeof setTimeout>;
  private expiry?: ReturnType<typeof setTimeout>;
  private checking = false;
  private queued = 0;
  constructor(private readonly release: () => void) {}
  private enqueue(action: () => Promise<void>) {
    this.queued++;
    this.chain = this.chain.then(action).finally(() => {
      this.queued--;
      this.idle();
    });
  }
  private idle() {
    if (this.clients.size || this.queued || this.expiry) return;
    clearInterval(this.timer);
    this.timer = undefined;
    this.expiry = setTimeout(this.release, 30000);
  }
  private peers(except: Client) {
    return [...this.clients].filter(
      (c) => c !== except && c.socket.readyState === 1 && Date.now() - c.checked < 6000,
    );
  }
  leave(c: Client) {
    if (!this.clients.delete(c)) return;
    for (const other of this.peers(c)) other.send({ type: "left", id: c.id });
    this.idle();
  }
  presence(c: Client, value: Awareness | null) {
    if (!this.clients.has(c) || Date.now() - c.checked >= 6000) return;
    if (!value) {
      c.presence = undefined;
      for (const other of this.peers(c)) other.send({ type: "left", id: c.id });
      return;
    }
    if (c.role === "viewer") delete value.drag;
    const now = Date.now();
    c.presence = {
      id: c.id,
      author: c.username,
      session_id: c.join.session,
      revision: String(now),
      updated_at: now,
      value: { ...value, username: c.username },
    };
    for (const other of this.peers(c)) other.send({ type: "peer", peer: c.presence });
  }
  join(c: Client) {
    if (this.queued >= 128) {
      c.socket.close(1013);
      return;
    }
    clearTimeout(this.expiry);
    this.expiry = undefined;
    this.enqueue(async () => {
      try {
        if (this.clients.size >= 128) throw new Failure(429);
        const info = await c.check(c.join.seq);
        if (c.socket.readyState !== 1) return;
        await this.refresh(c, true, info);
        if (c.socket.readyState !== 1) return;
        this.clients.add(c);
        for (const other of this.peers(c))
          if (other.presence) c.send({ type: "peer", peer: other.presence });
        this.timer ??= setInterval(() => this.poll(), 2500);
      } catch (error) {
        c.fail(error);
      }
    });
  }
  private poll() {
    if (this.checking || !this.clients.size) return;
    this.checking = true;
    this.enqueue(async () => {
      try {
        // Read the board once per room. Other credentials only obtain the
        // role/watermark, never another client's authorization or token.
        const [first, ...rest] = this.clients;
        if (!first) return;
        let board: CanvasResponse;
        try {
          board = await first.request<CanvasResponse>();
          this.adopt(first, board, false);
        } catch (error) {
          this.leave(first);
          first.fail(error);
          return;
        }
        await Promise.all(
          rest.map(async (c) => {
            try {
              const access = await c.check(this.seq);
              if (access.revision !== this.revision || access.seq !== this.seq) return;
              this.adopt(c, { ...board, role: access.role }, false);
            } catch (error) {
              this.leave(c);
              c.fail(error);
            }
          }),
        );
      } finally {
        this.checking = false;
      }
    });
  }
  private async refresh(c: Client, joining: boolean, info?: Journal) {
    this.adopt(c, await c.request<CanvasResponse>(), joining, info);
  }
  private adopt(c: Client, board: CanvasResponse, joining: boolean, info?: Journal) {
    const record = board.nodes.find(isCanvasRecord);
    if (!board.operation_api || !record?.revision || board.seq === undefined || !board.role)
      throw new Failure(503);
    const { nodes, ...meta } = board;
    const metadata = JSON.stringify({ ...meta, seq: undefined });
    c.role = board.role;
    if (c.role === "viewer" && c.presence?.value.drag) this.presence(c, null);
    c.checked = Date.now();
    if (!this.document || this.revision !== record.revision || this.seq !== board.seq) {
      if (this.document && board.seq < this.seq) throw new Failure(409);
      this.document = canvasSchema.parse(record.meta);
      this.revision = record.revision;
      this.seq = board.seq;
      this.states = {};
      this.epoch = randomUUID();
      this.bytes = 0;
      this.log = [];
    }
    if (joining) {
      const { epoch, revision, seq } = c.join;
      const tail = this.log.filter(({ commit }) => commit.seq > seq);
      // Never expose an operation preceding the current membership grant,
      // or forward opaque deltas submitted by an untrusted HTTP client.
      const resume =
        epoch === this.epoch &&
        info &&
        !info.reset &&
        info.seq === this.seq &&
        seq + tail.length === this.seq &&
        tail[0]?.commit.base === revision &&
        tail.every(
          ({ commit }, i) =>
            info.items[i]?.id === commit.id && info.items[i]?.revision === commit.revision,
        );
      if (resume || (revision === this.revision && seq === this.seq)) {
        if (resume) for (const { commit } of tail) c.send(commit);
        c.send({
          type: "ready",
          client: c.id,
          meta,
          epoch: this.epoch,
          revision: this.revision,
          ...(epoch === this.epoch ? {} : { states: this.states }),
        });
      } else this.snapshot(c, board);
    } else if (
      c.join.revision !== record.revision ||
      c.join.epoch !== this.epoch ||
      c.join.seq !== board.seq
    ) {
      this.snapshot(c, board);
    } else if (metadata !== c.meta) c.send({ type: "meta", meta });
    c.meta = metadata;
    c.join.revision = record.revision;
    c.join.epoch = this.epoch;
    c.join.seq = board.seq;
  }
  private snapshot(c: Client, board: CanvasResponse) {
    c.send({ type: "snapshot", client: c.id, board, epoch: this.epoch, states: this.states });
  }
  edit(c: Client, request: Edit) {
    if (!this.clients.has(c) || this.queued > 128) {
      c.socket.close(1013);
      return;
    }
    this.enqueue(async () => {
      if (!this.clients.has(c) || c.socket.readyState !== 1) return;
      try {
        if (c.role === "viewer") throw new Failure(403);
        if (!this.document || request.base !== this.revision || request.seq !== this.seq)
          throw new Failure(409);
        let next: CanvasDocument;
        try {
          next = applyDelta(this.document, request.delta);
        } catch {
          throw new Failure(422);
        }
        const delta = diffCanvas(this.document, next);
        let { states, updates } = diffText(this.document, next, this.states, c.username);
        const reset = Buffer.byteLength(JSON.stringify(states)) > 4 * 1024 * 1024;
        if (reset) {
          states = {};
          updates = {};
        }
        const oversized = Buffer.byteLength(JSON.stringify(delta)) > 500 * 1024;
        const result = await c.request<{ revision: string; seq: number; replayed: boolean }>(
          "",
          {
            document: next,
            operation: { id: request.id, delta: oversized ? { v: 1, snapshot: true } : delta },
          },
          this.revision,
        );
        if (result.replayed || result.seq !== this.seq + 1) throw new Failure(409);
        const commit: Commit = {
          type: "commit",
          sender: c.id,
          seq: result.seq,
          base: this.revision,
          revision: result.revision,
          id: request.id,
          delta,
          updates,
        };
        this.seq = result.seq;
        this.revision = result.revision;
        this.document = next;
        this.states = states;
        if (reset) {
          this.epoch = randomUUID();
          this.log = [];
          this.bytes = 0;
        }
        const bytes = Buffer.byteLength(JSON.stringify(commit));
        this.log.push({ commit, bytes });
        this.bytes += bytes;
        while (this.bytes > 8 * 1024 * 1024 || this.log.length > 256)
          this.bytes -= this.log.shift()?.bytes ?? 0;
        this.deliver(c, commit);
        if (reset) await this.refresh(c, false);
        await Promise.all(
          [...this.clients]
            .filter((p) => p !== c)
            .map(async (p) => {
              try {
                const info = await p.check(this.seq);
                if (
                  info.role !== p.role ||
                  info.revision !== commit.revision ||
                  info.seq !== commit.seq ||
                  p.join.revision !== commit.base ||
                  p.join.seq !== commit.seq - 1 ||
                  p.join.epoch !== this.epoch
                ) {
                  this.enqueue(async () => {
                    try {
                      await this.refresh(p, false);
                    } catch (error) {
                      this.leave(p);
                      p.fail(error);
                    }
                  });
                } else this.deliver(p, commit);
              } catch (error) {
                this.leave(p);
                p.fail(error);
              }
            }),
        );
      } catch (error) {
        const status = error instanceof Failure ? error.status : 503;
        if (status === 409 || status === 403) {
          try {
            await this.refresh(c, false);
          } catch (failure) {
            this.leave(c);
            c.fail(failure);
            return;
          }
        }
        c.send({ type: "rejected", id: request.id, status });
      }
    });
  }
  private deliver(c: Client, commit: Commit) {
    c.send(commit);
    c.join.revision = commit.revision;
    c.join.seq = commit.seq;
  }
}
