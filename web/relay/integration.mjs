// Run against an isolated, loopback Morph service with three test accounts.
// MORPH_CANVAS_TEST_{ORIGIN,OWNER,EDITOR,VIEWER,PASSWORD} are all required.
import assert from "node:assert/strict";
import { randomUUID } from "node:crypto";
import { EventEmitter, once } from "node:events";
import WebSocket from "ws";
import * as Y from "yjs";

function env(key) {
  const name = "MORPH_CANVAS_TEST_" + key;
  assert(process.env[name], "Missing " + name);
  return process.env[name];
}
const origin = new URL(env("ORIGIN"));
assert(["127.0.0.1", "[::1]", "localhost"].includes(origin.hostname));
assert(["http:", "https:"].includes(origin.protocol));
const names = [env("OWNER"), env("EDITOR"), env("VIEWER")];
assert.equal(new Set(names).size, 3);
const sockets = new Set();

async function api(auth, route, method = "GET", body, revision) {
  const response = await fetch(new URL("/api/" + route, origin), {
    method,
    headers: {
      Authorization: auth,
      "Content-Type": "application/json",
      ...(revision && { "If-Match": revision }),
    },
    redirect: "error",
    signal: AbortSignal.timeout(10000),
    body: JSON.stringify(body),
  });
  assert(response.ok, method + " " + route + " returned " + response.status);
  return response.status === 204 ? undefined : response.json();
}

async function login(name) {
  const basic = Buffer.from(name + ":" + env("PASSWORD")).toString("base64");
  const { token } = await api("Basic " + basic, "login", "POST", {});
  assert(token);
  return token;
}

async function join(session, token, cursor = { revision: "initial", seq: 0, epoch: "" }) {
  const url = new URL("/api/canvas/live", origin);
  url.protocol = url.protocol === "https:" ? "wss:" : "ws:";
  const socket = new WebSocket(url, { origin: origin.origin, handshakeTimeout: 5000 });
  sockets.add(socket);
  const inbox = [];
  const queue = new EventEmitter();
  function push(message) {
    inbox.push(message);
    queue.emit("receive");
  }
  socket.on("message", (data) => push(JSON.parse(data.toString())));
  socket.on("close", (code) => {
    sockets.delete(socket);
    push({ type: "close", code });
  });
  socket.on("error", (error) => push({ type: "error", error }));
  await once(socket, "open");
  const send = (message) => socket.send(JSON.stringify(message));
  send({ type: "join", session, token, ...cursor });
  async function next(type) {
    const signal = AbortSignal.timeout(10000);
    // Roster changes may arrive between commits, independently of the journal.
    while (!inbox.length || (inbox[0].type !== type && ["meta", "left"].includes(inbox[0].type))) {
      if (inbox.length) {
        inbox.shift();
        continue;
      }
      try {
        await once(queue, "receive", { signal });
      } catch {
        assert.fail("Timed out waiting for " + type);
      }
    }
    const message = inbox.shift();
    if (message.error) throw message.error;
    assert.equal(
      message.type,
      type,
      "Expected " + type + ", received " + message.type + (message.code ?? ""),
    );
    return message;
  }
  function edit(head, items) {
    const id = randomUUID();
    send({ type: "edit", id, seq: head.seq, base: head.revision, delta: { v: 1, items } });
    return id;
  }
  return { next, send, edit, close: () => socket.close() };
}

function patch(set) {
  return { patch: [{ id: "note", set }] };
}

async function verify(session, tokens) {
  const [ownerToken, editorToken, viewerToken] = tokens;
  const auth = "Bearer " + ownerToken;
  const route = "canvas/" + session;
  const grant = (username, role) => api(auth, route + "/members", "POST", { username, role });
  await grant(names[1], "editor");
  await grant(names[2], "viewer");
  const peers = await Promise.all(tokens.map((token) => join(session, token)));
  const [owner, editor, viewer] = peers;
  const snapshots = await Promise.all(peers.map((c) => c.next("snapshot")));
  assert.deepEqual(
    snapshots.map((m) => m.board.role),
    ["owner", "editor", "viewer"],
  );
  const { board, epoch } = snapshots[0];
  assert.equal(board.seq, 0);
  assert(board.operation_api);
  let head = { seq: 0, revision: board.nodes[0].revision, epoch };
  const ids = [];
  async function broadcast(clients) {
    const messages = await Promise.all(clients.map((c) => c.next("commit")));
    const first = messages[0];
    for (const copy of messages) assert.deepEqual(copy, first);
    assert.equal(first.seq, head.seq + 1);
    assert.equal(first.base, head.revision);
    ids.push(first.id);
    head = { seq: first.seq, revision: first.revision, epoch };
    return first;
  }

  const note = { id: "note", kind: "note", text: "palette", x: 10, y: 15, width: 260, height: 200 };
  const seed = owner.edit(head, { add: [note] });
  assert.equal((await broadcast(peers)).id, seed);
  const drag = [{ id: "note", x: 50, y: 10, width: 260, height: 200 }];
  for (const sender of [editor, viewer]) {
    sender.send({
      type: "presence",
      value: { selected: ["note"], cursor: { x: 1, y: 3 }, drag, username: "spoof" },
    });
    for (const receiver of peers.filter((c) => c !== sender)) {
      const { peer } = await receiver.next("peer");
      assert.equal(peer.value.username, sender === editor ? names[1] : names[2]);
      assert.deepEqual(peer.value.drag, sender === editor ? drag : undefined);
      assert.deepEqual(peer.value.cursor, { x: 1, y: 3 });
    }
    sender.send({ type: "presence", value: null });
    for (const receiver of peers.filter((c) => c !== sender)) await receiver.next("left");
  }
  const denied = viewer.edit(head, patch({ text: "viewer" }));
  assert.deepEqual(await viewer.next("rejected"), { type: "rejected", id: denied, status: 403 });
  const invalid = editor.edit(head, patch({ group: "missing" }));
  assert.deepEqual(await editor.next("rejected"), { type: "rejected", id: invalid, status: 422 });

  // Both edits start at the same revision. Exactly one wins the first CAS.
  const competing = [
    { client: owner, items: patch({ x: 80, y: 100 }) },
    { client: editor, items: patch({ title: "Collaboration" }) },
  ].map((op) => ({ ...op, id: op.client.edit(head, op.items) }));
  const winner = await broadcast(peers);
  const loser = competing.find((op) => op.id !== winner.id);
  assert(competing.some((op) => op.id === winner.id));
  assert.deepEqual(await loser.client.next("rejected"), {
    type: "rejected",
    id: loser.id,
    status: 409,
  });
  const retry = loser.client.edit(head, loser.items);
  assert.equal((await broadcast(peers)).id, retry);
  const disconnected = head;
  viewer.close();
  await viewer.next("close");

  // The replayed Yjs updates must reproduce the exact materialized text.
  const replica = new Y.Doc();
  const text = replica.getText("text");
  replica.clientID = 0;
  text.insert(0, note.text);
  const missed = [];
  for (const value of ["warm palette", "warm palette 🌅"]) {
    const id = editor.edit(head, patch({ text: value }));
    const commit = await broadcast([owner, editor]);
    assert.equal(commit.id, id);
    missed.push(commit);
    Y.applyUpdate(replica, Buffer.from(commit.updates.note.split(".")[1], "base64"));
    assert.equal(text.toString(), value);
  }
  replica.destroy();
  const resumed = await join(session, viewerToken, disconnected);
  for (const expected of missed) assert.deepEqual(await resumed.next("commit"), expected);
  const ready = await resumed.next("ready");
  assert.equal(ready.revision, head.revision);
  assert.equal(ready.meta.seq, head.seq);
  assert.equal(ready.epoch, epoch);

  // A downgrade must take effect even when its metadata hasn't been polled yet.
  await grant(names[1], "viewer");
  const changed = editor.edit(head, patch({ title: "blocked" }));
  assert.equal((await editor.next("meta")).meta.role, "viewer");
  assert.deepEqual(await editor.next("rejected"), { type: "rejected", id: changed, status: 403 });
  await grant(names[1], "remove");
  const detached = head;
  owner.edit(head, patch({ title: "after removal" }));
  await broadcast([owner, resumed]);
  assert.equal((await editor.next("close")).code, 4403);
  const forbidden = await join(session, editorToken, detached);
  assert.equal((await forbidden.next("close")).code, 4403);
  await grant(names[1], "editor");
  const rejoined = await join(session, editorToken, detached);
  const latest = await rejoined.next("snapshot");
  assert.equal(latest.board.seq, head.seq);
  const persisted = await api(auth, route);
  assert.deepEqual(persisted.nodes[0].meta.items, [
    { ...note, x: 80, y: 100, title: "after removal", text: "warm palette 🌅" },
  ]);
  const journal = await api(auth, route + "/operations?after=0");
  assert.deepEqual(
    journal.items.map((item) => item.id),
    ids,
  );
  assert.equal(journal.revision, head.revision);
  // A legacy or Chat write can change the revision without advancing the
  // operation journal. Every connected peer must adopt the same new epoch.
  const external = persisted.nodes[0].meta;
  external.items[0].text = "external checkpoint";
  const saved = await api(auth, route, "PUT", external, head.revision);
  const snapshotsAfterWrite = await Promise.all(
    [owner, resumed, rejoined].map((peer) => peer.next("snapshot")),
  );
  for (const checkpoint of snapshotsAfterWrite) {
    assert.notEqual(checkpoint.epoch, epoch);
    assert.equal(checkpoint.epoch, snapshotsAfterWrite[0].epoch);
    assert.equal(checkpoint.board.seq, head.seq);
    assert.equal(checkpoint.board.nodes[0].revision, saved.revision);
    assert.deepEqual(checkpoint.board.nodes[0].meta, external);
    assert.deepEqual(checkpoint.states, {});
  }
  const oldCursor = await join(session, ownerToken, head);
  assert.equal((await oldCursor.next("snapshot")).epoch, snapshotsAfterWrite[0].epoch);
  console.log(
    "Canvas integration passed for three roles, presence, CAS retry, ordered replay, Yjs, revocation, re-grant and external checkpoints.",
  );
}

const tokens = await Promise.all(names.map(login));
const ownerAuth = "Bearer " + tokens[0];
const { id } = await api(ownerAuth, "sessions", "POST", {
  name: "Canvas relay integration " + randomUUID(),
});
assert.match(id, /^[\w-]+$/);
try {
  await verify(id, tokens);
} finally {
  for (const socket of sockets) socket.terminate();
  await api(ownerAuth, "sessions/" + id, "DELETE");
}
