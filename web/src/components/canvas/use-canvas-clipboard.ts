import { type ClipboardEvent, useEffect, useRef, useState } from "react";
import { api, errorMessage } from "@/lib/api";
import { getToken } from "@/lib/auth";
import type { Point } from "@/lib/canvas";
import {
  type CanvasFragment,
  canvasFragment,
  clipboardFormats,
  pasteCanvasFragment,
  readCanvasClipboard,
  readCanvasFragment,
  writeCanvasClipboard,
} from "@/lib/canvas-clipboard";
import type { CanvasStore } from "@/lib/canvas-store";

function nativeClipboard(target: EventTarget) {
  return (
    target instanceof Element && !!target.closest("input, textarea, select, [contenteditable=true]")
  );
}

function quantity(count: number, noun: string) {
  return `${count} ${noun}${count === 1 ? "" : "s"}`;
}

function referenceNotice(value: CanvasFragment) {
  return value.references ? ` with ${quantity(value.references, "frozen reference")}` : "";
}

export function useCanvasClipboard({
  store,
  sessionId,
  selected,
  onSelect,
  point,
  onError,
}: {
  store: CanvasStore;
  sessionId: string;
  selected: string[];
  onSelect: (ids: string[]) => void;
  point: () => Point;
  onError: (message: string) => void;
}) {
  const [notice, setNotice] = useState("");
  const busy = useRef(false);
  const lifecycle = useRef<object | null>(null);
  const repeated = useRef({ value: "", point: { x: 0, y: 0 }, count: 0 });
  useEffect(() => {
    const owner = { store, sessionId };
    lifecycle.current = owner;
    return () => {
      if (lifecycle.current === owner) lifecycle.current = null;
    };
  }, [store, sessionId]);
  useEffect(() => {
    if (!notice || busy.current) return;
    const timer = window.setTimeout(() => setNotice(""), 6000);
    return () => window.clearTimeout(timer);
  }, [notice]);
  function fragment(ids: string[], upstream = false) {
    return canvasFragment(
      store.getSnapshot().document,
      ids,
      sessionId,
      window.location.origin,
      upstream,
    );
  }
  function copied(value: CanvasFragment) {
    setNotice(`Copied ${quantity(value.selected.length, "card")}${referenceNotice(value)}.`);
  }
  function onCopy(event: ClipboardEvent) {
    if (nativeClipboard(event.target) || !window.getSelection()?.isCollapsed || !selected.length)
      return;
    try {
      const value = fragment(selected);
      const formats = clipboardFormats(value);
      for (const [type, text] of Object.entries(formats)) event.clipboardData.setData(type, text);
      event.preventDefault();
      event.stopPropagation();
      onError("");
      copied(value);
    } catch (error) {
      onError(errorMessage(error));
    }
  }
  async function copy(ids: string[], upstream = false) {
    try {
      const value = fragment(ids, upstream);
      await writeCanvasClipboard(value);
      if (lifecycle.current) {
        onError("");
        copied(value);
      }
    } catch (error) {
      if (lifecycle.current) onError(errorMessage(error));
    }
  }
  async function paste(value: CanvasFragment, position = point()) {
    if (busy.current) return;
    const token = getToken();
    const owner = lifecycle.current;
    const active = () => owner && lifecycle.current === owner && token === getToken();
    try {
      onError("");
      if (store.getSnapshot().role === "viewer") throw new Error("This canvas is read only.");
      if (value.origin !== window.location.origin)
        throw new Error("Copy cards from this Morph service before pasting.");
      const files = value.document.items.flatMap((item) =>
        item.kind === "file"
          ? [{ id: item.id, source_id: value.sources[item.id] ?? item.id, file: item.file }]
          : [],
      );
      if (files.length && store.getSnapshot().role !== "owner")
        throw new Error("Only the conversation owner can paste media into this shared canvas.");
      const serialized = JSON.stringify(value);
      const previous = repeated.current;
      const count =
        previous.value === serialized &&
        previous.point.x === position.x &&
        previous.point.y === position.y
          ? previous.count + 1
          : 0;
      const at = { x: position.x + count * 24, y: position.y + count * 24 };
      // Validate capacity and references before copying any media.
      pasteCanvasFragment(
        store.getSnapshot().document,
        value,
        at,
        Object.fromEntries(files.map((entry) => [entry.id, entry.file])),
      );
      busy.current = true;
      setNotice(
        files.length ? `Copying ${quantity(files.length, "media file")}…` : "Pasting cards…",
      );
      const transferred = files.length
        ? await api.copyCanvasFiles(sessionId, value.session, files)
        : [];
      if (!active()) return;
      if (store.getSnapshot().role === "viewer") throw new Error("This canvas is read only.");
      const pasted = pasteCanvasFragment(
        store.getSnapshot().document,
        value,
        at,
        Object.fromEntries(transferred.map((entry) => [entry.id, entry.file])),
      );
      store.change(pasted.document);
      onSelect(pasted.selected);
      repeated.current = { value: serialized, point: position, count };
      setNotice(
        `Pasted ${quantity(pasted.selected.length, "card")}${referenceNotice(value)}. Undo removes this paste.`,
      );
    } catch (error) {
      if (active()) {
        setNotice("");
        onError(errorMessage(error));
      }
    } finally {
      busy.current = false;
    }
  }
  function onPaste(event: ClipboardEvent) {
    if (nativeClipboard(event.target)) return;
    try {
      const value = readCanvasFragment(event.clipboardData);
      if (!value) return;
      event.preventDefault();
      event.stopPropagation();
      void paste(value);
    } catch (error) {
      event.preventDefault();
      onError(errorMessage(error));
    }
  }
  async function pasteFromMenu(position: Point) {
    try {
      const value = await readCanvasClipboard();
      if (!lifecycle.current) return;
      if (!value) throw new Error("Copy canvas cards first, then paste them here.");
      await paste(value, position);
    } catch (error) {
      if (lifecycle.current) onError(errorMessage(error));
    }
  }
  return { onCopy, onPaste, copy, pasteFromMenu, notice };
}
