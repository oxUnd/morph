import { describe, expect, it } from "vitest";
import * as Y from "yjs";
import { type CanvasDocument, emptyCanvas } from "./canvas";
import { diffText, mergeText, rebaseConcurrentText, replaceRebasedText } from "./canvas-text";

function board(text: string, prompt = "海边"): CanvasDocument {
  const rect = { x: 0, y: 0, width: 200, height: 200 };
  return {
    ...emptyCanvas(),
    items: [
      { ...rect, id: "note", kind: "note", text },
      { ...rect, id: "step", kind: "generation", modality: "image", prompt },
    ],
  };
}

describe("shared canvas text", () => {
  it("merges independent edits to notes and generation prompts in either order", () => {
    const base = board("A😀B");
    const left = board("New A😄B", "夏日海边");
    const right = board("A😀B end", "海边逆光");
    const a = diffText(base, left);
    const b = diffText(base, right);
    const ab = mergeText(left, right, b.updates, a.states);
    const ba = mergeText(right, left, a.updates, b.states);
    expect(ab.document).toEqual(board("New A😄B end", "夏日海边逆光"));
    expect(ba).toEqual(ab);
    expect(mergeText(ab.document, ab.document, a.updates, ab.states)).toEqual(ab);
  });

  it("interleaves insertions into empty text without losing either author's input", () => {
    const base = board("");
    const left = board("hi");
    const right = board("你好");
    const a = diffText(base, left);
    const b = diffText(base, right);
    const ab = mergeText(left, right, b.updates, a.states);
    const ba = mergeText(right, left, a.updates, b.states);
    expect(ab.document.items[0]).toMatchObject({
      text: expect.stringMatching(/^(hi你好|你好hi)$/),
    });
    expect(ab.document).toEqual(ba.document);
  });

  it("preserves unrelated middle edits inside a debounced multi-splice change", () => {
    const base = board("left right");
    const local = board("(left right)");
    const remote = board("left and right");
    const { states } = diffText(base, remote);
    const result = rebaseConcurrentText(base, local, remote, {}, states);
    expect(result.base).toEqual(remote);
    expect(result.local).toEqual(board("(left and right)"));
    expect(rebaseConcurrentText(base, local, remote)).toEqual(result);
    expect(rebaseConcurrentText(base, local, local).local).toEqual(local);
  });

  it("restores a serialized checkpoint and encodes incremental edits only", () => {
    const base = board("x".repeat(19_000));
    const left = board(`${"x".repeat(19_000)}a`);
    const { states, updates } = diffText(base, left);
    expect(updates.note.length).toBeLessThan(256);
    const next = board(`${"x".repeat(19_000)}b`);
    const change = diffText(left, next, JSON.parse(JSON.stringify(states)));
    expect(mergeText(left, left, change.updates, states)).toEqual({
      document: next,
      states: change.states,
    });
    expect(diffText(next, emptyCanvas(), change.states)).toEqual({ states: {}, updates: {} });
    expect(mergeText(base, emptyCanvas(), updates).document).toEqual(emptyCanvas());
  });

  it("retains one clock for repeated serial commits from a relay writer", () => {
    let states = {};
    let saved = board("");
    for (let count = 1; count <= 100; count++) {
      const next = board("a".repeat(count));
      const change = diffText(saved, next, states, "writer");
      const received = mergeText(saved, next, change.updates, states);
      expect(received.states).toEqual(change.states);
      expect(received.states.note.length).toBeLessThan(256);
      states = received.states;
      saved = next;
    }
  });
  it("undoes and redoes local typing without undoing a collaborator's words", () => {
    const entry = board("scene");
    const base = board("wide scene");
    const remote = board("wide scene at night");
    const old = diffText(entry, base);
    const current = diffText(base, remote, old.states);
    const undo = replaceRebasedText(base, entry, remote, remote, old.states, current.states);
    expect(undo).toEqual(board("scene at night"));
    const undoStates = diffText(remote, undo, current.states);
    const last = board("scene at night!");
    const lastStates = diffText(undo, last, undoStates.states);
    expect(
      replaceRebasedText(undo, remote, last, last, undoStates.states, lastStates.states),
    ).toEqual(board("wide scene at night!"));
  });

  it("does not resurrect overwritten text when selectively undoing a replacement", () => {
    const entry = board("blue sky");
    const base = board("red sky");
    const remote = board("green sky");
    const old = diffText(entry, base);
    const current = diffText(base, remote, old.states);
    expect(replaceRebasedText(base, entry, remote, remote, old.states, current.states)).toEqual(
      remote,
    );
  });

  it("replays simultaneous offline insertions at the same caret in stable order", () => {
    const base = board("A");
    const left = board("A1");
    const right = board("A2");
    const a = rebaseConcurrentText(base, left, right);
    const b = rebaseConcurrentText(base, right, left);
    expect(a.local).toEqual(board("A12"));
    expect(b.local).toEqual(a.local);
  });

  it("leaves incompatible epochs and oversized merges for explicit conflict handling", () => {
    const base = board("scene");
    const local = board("wide scene");
    const remote = board("new script");
    const update = diffText(base, local);
    expect(() => mergeText(remote, remote, update.updates)).toThrow(/checkpoint/);
    expect(mergeText(local, remote, {}, update.states).states).toEqual({});
    const other = diffText(board("other"), remote);
    expect(rebaseConcurrentText(base, local, remote, {}, other.states)).toEqual({ base, local });
    const full = board("x".repeat(19_999));
    const edit = board(`${"x".repeat(19_999)}y`);
    expect(rebaseConcurrentText(full, edit, board(`z${"x".repeat(19_999)}`))).toEqual({
      base: full,
      local: edit,
    });
  });

  it("bounds a whole-note replacement and keeps Unicode boundaries on a large paste", () => {
    const base = board("😀".repeat(10_000));
    const next = board("🙃".repeat(10_000));
    const { updates } = diffText(base, next);
    expect(mergeText(base, base, updates).document).toEqual(next);
    const last = board(`${"🙃".repeat(9999)}😄`);
    expect(mergeText(next, next, diffText(next, last).updates).document).toEqual(last);
  });
  it("rejects stale or non-text updates and treats special node names as opaque IDs", () => {
    const base = board("abc");
    const next = board("abcd");
    base.items[0].id = next.items[0].id = "__proto__";
    const { updates } = diffText(base, next);
    expect(mergeText(base, base, JSON.parse(JSON.stringify(updates))).document).toEqual(next);
    const invalid = new Y.Doc();
    invalid.getText("text").insertEmbed(0, { image: "file" });
    updates[base.items[0].id] =
      updates[base.items[0].id].slice(0, 17) +
      btoa(String.fromCharCode(...Y.encodeStateAsUpdate(invalid)));
    expect(() => mergeText(base, next, updates)).toThrow(/plain canvas text/);
  });
});
