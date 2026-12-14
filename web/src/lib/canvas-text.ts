import diff from "fast-diff";
import * as Y from "yjs";
import type { CanvasDocument, CanvasItem } from "./canvas";

// Isolate each editable field. No model settings, execution results or file references
// enter the shared text document. A missing state means a fresh plain-text checkpoint.
export type TextStates = Record<string, string>;
export type TextUpdates = Record<string, string>;
type Editable = Extract<CanvasItem, { kind: "note" | "generation" }>;
type Replica = { doc: Y.Doc; text: Y.Text; epoch: string };

const maxLength = 20_000;
const maxState = 256 * 1024;
const editable = (item?: CanvasItem): item is Editable =>
  item?.kind === "note" || item?.kind === "generation";
const value = (item: Editable) => (item.kind === "note" ? item.text : item.prompt);
const assign = (item: Editable, text: string): Editable =>
  item.kind === "note" ? { ...item, text } : { ...item, prompt: text };
const lookup = (record: TextStates, id: string) =>
  Object.hasOwn(record, id) ? record[id] : undefined;

function index(document: CanvasDocument) {
  return new Map(document.items.filter(editable).map((item) => [item.id, item]));
}

// An epoch identifies the common seed, not the latest edit. External edits and
// compaction start a new seed so a stale update cannot target unrelated characters.
function fingerprint(key: string) {
  let a = 2166136261;
  let b = 5381;
  for (let i = 0; i < key.length; i++) {
    const code = key.charCodeAt(i);
    a = Math.imul(a ^ code, 16777619);
    b = Math.imul(b, 33) ^ code;
  }
  return (a >>> 0).toString(16).padStart(8, "0") + (b >>> 0).toString(16).padStart(8, "0");
}

function encode(epoch: string, bytes: Uint8Array) {
  let binary = "";
  for (let i = 0; i < bytes.length; i += 8192)
    binary += String.fromCharCode(...bytes.subarray(i, i + 8192));
  return `${epoch}.${btoa(binary)}`;
}

function apply(replica: Replica, update: string) {
  if (
    typeof update !== "string" ||
    update.length > maxState ||
    !update.startsWith(`${replica.epoch}.`)
  )
    throw new Error("Canvas text checkpoint changed.");
  const bytes = Uint8Array.from(atob(update.slice(17)), (char) => char.charCodeAt(0));
  const { doc, text } = replica;
  const { structs } = Y.decodeUpdate(bytes);
  for (const struct of structs) {
    if (
      !(struct instanceof Y.Item) ||
      !(struct.content instanceof Y.ContentString || struct.content instanceof Y.ContentDeleted) ||
      struct.parentSub !== null ||
      (struct.parent !== null && String(struct.parent) !== "text")
    )
      throw new Error("Expected plain canvas text.");
  }
  Y.applyUpdate(doc, bytes);
  if (
    doc.store.pendingDs ||
    doc.store.pendingStructs ||
    doc.share.size !== 1 ||
    text.length > maxLength
  )
    throw new Error("Incomplete or oversized canvas text update.");
}

function fresh(content: string, epoch: string): Replica {
  const doc = new Y.Doc();
  const text = doc.getText("text");
  // Every peer uses identical seed character IDs. Subsequent edits retain
  // Yjs's random per-replica identity, including edits made while offline.
  const client = doc.clientID;
  doc.clientID = 0;
  text.insert(0, content);
  doc.clientID = client || 1;
  return { doc, text, epoch };
}

function open(item: Editable, state?: string): Replica {
  if (!state)
    return fresh(value(item), fingerprint(JSON.stringify([item.kind, item.id, value(item)])));
  if (!/^[0-9a-f]{16}\./.test(state)) throw new Error("Invalid canvas text checkpoint.");
  const replica = fresh("", state.slice(0, 16));
  apply(replica, state);
  if (replica.text.toString() !== value(item)) throw new Error("Canvas text checkpoint changed.");
  return replica;
}

// Bound the quadratic path in Myers diff on a large paste/rewrite. Anchor
// unchanged blocks first. Even a complete rewrite is a single delete/insert.
export function textChanges(before: string, after: string, semantic = false): diff.Diff[] {
  if (before === after) return [[diff.EQUAL, before]];
  if (before.length + after.length <= 2048) return diff(before, after, undefined, semantic);
  const limit = Math.min(before.length, after.length);
  let left = 0;
  let right = 0;
  while (left < limit && before[left] === after[left]) left++;
  if (left && /[\uD800-\uDBFF]/.test(before[left - 1])) left--;
  while (right < limit - left && before.at(-right - 1) === after.at(-right - 1)) right++;
  if (right && /[\uDC00-\uDFFF]/.test(before[before.length - right])) right--;
  if (left || right) {
    const middle = textChanges(
      before.slice(left, before.length - right),
      after.slice(left, after.length - right),
      semantic,
    );
    if (left) middle.unshift([diff.EQUAL, before.slice(0, left)]);
    if (right) middle.push([diff.EQUAL, before.slice(-right)]);
    return middle;
  }
  if (limit >= 256) {
    for (const fraction of [0.5, 0.25, 0.75]) {
      let start = Math.floor(before.length * fraction) - 32;
      if (/[\uDC00-\uDFFF]/.test(before[start])) start--;
      let end = start + 64;
      if (/[\uD800-\uDBFF]/.test(before[end - 1])) end++;
      const anchor = before.slice(start, end);
      const position = after.indexOf(anchor);
      if (position === -1) continue;
      return [
        ...textChanges(before.slice(0, start), after.slice(0, position), semantic),
        [diff.EQUAL, anchor],
        ...textChanges(before.slice(end), after.slice(position + anchor.length), semantic),
      ];
    }
  }
  const changes: diff.Diff[] = [];
  if (before) changes.push([diff.DELETE, before]);
  if (after) changes.push([diff.INSERT, after]);
  return changes;
}

function edit(replica: Replica, next: string) {
  const { doc, text } = replica;
  const before = text.toString();
  if (next.length > maxLength || before === next) throw new Error("Invalid canvas text edit.");
  let update: Uint8Array | undefined;
  doc.once("update", (bytes: Uint8Array) => {
    update = bytes;
  });
  // Preserve interior spans when debouncing more than one insertion. Y.Text
  // and browser selections both use UTF-16 code units.
  doc.transact(() => {
    let offset = 0;
    for (const [op, part] of textChanges(before, next)) {
      if (op === diff.DELETE) text.delete(offset, part.length);
      else {
        if (op === diff.INSERT) text.insert(offset, part);
        offset += part.length;
      }
    }
  });
  if (!update || text.toString() !== next) throw new Error("Invalid canvas text edit.");
  const encoded = encode(replica.epoch, update);
  if (encoded.length > maxState) throw new Error("Canvas text edit is too large.");
  return encoded;
}

// During native IME composition the browser owns a short-lived local edit.
// Reconcile that edit with the latest visible text before publishing it.
export function finishComposition(base: string, local: string, remote: string) {
  if (local === base || local === remote) return remote;
  if (remote === base) return local;
  const target = fresh(base, "0000000000000000");
  edit(target, remote);
  const mine = fresh(base, target.epoch);
  apply(target, edit(mine, local));
  return target.text.toString();
}

function checkpoint(replica: Replica, states: TextStates, id: string) {
  const encoded = encode(replica.epoch, Y.encodeStateAsUpdate(replica.doc));
  // Both ends fold the same acknowledged update into the materialized text.
  // Omit its old Yjs history once the next update must start from a new seed.
  if (encoded.length <= maxState) states[id] = encoded;
}

export function diffText(
  base: CanvasDocument,
  next: CanvasDocument,
  previous: TextStates = {},
  writer?: string,
) {
  // A serialized relay writer can reuse its Yjs clock across acknowledgments.
  // Independent/offline replicas always retain distinct random identities.
  const client = writer ? Number.parseInt(fingerprint(writer).slice(0, 8), 16) || 1 : undefined;
  const original = index(base);
  const updates: TextUpdates = Object.create(null);
  const states: TextStates = Object.create(null);
  for (const item of next.items) {
    if (!editable(item)) continue;
    const before = original.get(item.id);
    if (before?.kind !== item.kind) continue;
    const state = lookup(previous, item.id);
    if (value(before) === value(item)) {
      if (state) states[item.id] = state;
      continue;
    }
    const replica = open(before, state);
    if (client) replica.doc.clientID = client;
    updates[item.id] = edit(replica, value(item));
    checkpoint(replica, states, item.id);
  }
  return { updates, states };
}

export function mergeText(
  base: CanvasDocument,
  next: CanvasDocument,
  updates: TextUpdates,
  previous: TextStates = {},
) {
  const original = index(base);
  const states: TextStates = Object.create(null);
  const items = next.items.map((item) => {
    if (!editable(item)) return item;
    const before = original.get(item.id);
    if (before?.kind !== item.kind) return item;
    const state = lookup(previous, item.id);
    const update = lookup(updates, item.id);
    if (update === undefined) {
      if (state && value(before) === value(item)) states[item.id] = state;
      return item;
    }
    const replica = open(before, state);
    apply(replica, update);
    checkpoint(replica, states, item.id);
    return assign(item, replica.text.toString());
  });
  return { document: { ...next, items }, states };
}

// A peer may have replaced a word or phrase after a local replacement. An
// inverse edit must not reinsert the original word into the peer's new text.
// Skip only the overlapping inverse hunks. Yjs retains peer insertions even
// inside a span being undone.
function effectiveInverse(before: string, prior: string, remote: string) {
  const removed = new Uint8Array(before.length);
  let offset = 0;
  for (const [op, part] of textChanges(before, remote, true)) {
    if (op === diff.DELETE) removed.fill(1, offset, offset + part.length);
    if (op !== diff.INSERT) offset += part.length;
  }
  offset = 0;
  let effective = "";
  let overwritten: boolean | undefined;
  for (const [op, part] of textChanges(before, prior, true)) {
    if (op === diff.INSERT) {
      if (!(overwritten ?? (!before.length || removed[offset] || removed[offset - 1])))
        effective += part;
      continue;
    }
    if (op === diff.DELETE)
      overwritten = removed.subarray(offset, offset + part.length).includes(1);
    else overwritten = undefined;
    if (op === diff.EQUAL || overwritten) effective += part;
    offset += part.length;
  }
  return effective;
}

// Project a local change (or the inverse of a history entry) onto the remote
// replica. If reconnect lost both states, the saved common board seeds both.
// Incompatible checkpoints fall back to explicit conflicts, never a blind write.
function project(
  base: CanvasDocument,
  local: CanvasDocument,
  remote: CanvasDocument,
  oldStates: TextStates,
  newStates: TextStates,
  history: boolean,
) {
  const original = index(base);
  const theirs = index(remote);
  const merged = new Map<string, string>();
  for (const item of local.items) {
    if (!editable(item)) continue;
    const before = original.get(item.id);
    const other = theirs.get(item.id);
    if (
      before?.kind !== item.kind ||
      other?.kind !== item.kind ||
      value(item) === value(before) ||
      value(other) === value(before)
    )
      continue;
    if (value(item) === value(other)) {
      merged.set(item.id, value(item));
      continue;
    }
    const change = history
      ? effectiveInverse(value(before), value(item), value(other))
      : value(item);
    if (change === value(before)) continue;
    const previous = lookup(oldStates, item.id);
    const current = lookup(newStates, item.id);
    try {
      const mine = open(before, previous);
      const target = current ? open(other, current) : open(before, previous);
      if (!current) {
        if (previous) continue;
        // Reconstruct an offline pair in a stable order when two peers
        // inserted at exactly the same offset with no surviving checkpoint.
        target.doc.clientID = change < value(other) ? 2 : 1;
        mine.doc.clientID = change < value(other) ? 1 : 2;
        edit(target, value(other));
      } else {
        let client = 0xffffffff;
        while (target.doc.store.clients.has(client) || mine.doc.store.clients.has(client)) client--;
        mine.doc.clientID = client;
      }
      apply(target, edit(mine, change));
      merged.set(item.id, target.text.toString());
    } catch {
      // Checkpoint changed, update exceeds schema limits or a dependency was compacted.
    }
  }
  return merged;
}

export function rebaseConcurrentText(
  base: CanvasDocument,
  local: CanvasDocument,
  remote: CanvasDocument,
  oldStates: TextStates = {},
  newStates: TextStates = {},
) {
  const merged = project(base, local, remote, oldStates, newStates, false);
  if (!merged.size) return { base, local };
  const theirs = index(remote);
  return {
    base: {
      ...base,
      items: base.items.map((item) => {
        const other = theirs.get(item.id);
        return editable(item) && other && merged.has(item.id) ? assign(item, value(other)) : item;
      }),
    },
    local: {
      ...local,
      items: local.items.map((item) => {
        const text = merged.get(item.id);
        return editable(item) && text !== undefined ? assign(item, text) : item;
      }),
    },
  };
}

export function replaceRebasedText(
  base: CanvasDocument,
  entry: CanvasDocument,
  remote: CanvasDocument,
  rebased: CanvasDocument,
  oldStates: TextStates = {},
  newStates: TextStates = {},
): CanvasDocument {
  const merged = project(base, entry, remote, oldStates, newStates, true);
  if (!merged.size) return rebased;
  return {
    ...rebased,
    items: rebased.items.map((item) => {
      const text = merged.get(item.id);
      return editable(item) && text !== undefined ? assign(item, text) : item;
    }),
  };
}
