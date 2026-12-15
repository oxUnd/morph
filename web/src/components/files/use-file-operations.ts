import { useQuery, useQueryClient } from "@tanstack/react-query";
import { type KeyboardEvent, useEffect, useMemo, useRef, useState } from "react";
import type { useFilePages } from "@/hooks/use-file-pages";
import { locale, quantity, useMessages } from "@/i18n";
import { ApiError, api } from "@/lib/api";
import type { FileJob, FileTag, FileTarget, ManagedFile } from "@/lib/files";
import { commandId, useUploads } from "./use-uploads";

export const identity = (file: FileTarget) => `${file.root}:${file.path}`;
export const parentOf = (file: FileTarget): FileTarget => ({
  root: file.root,
  path: file.path.slice(0, Math.max(0, file.path.lastIndexOf("/"))),
});
type Clip = { files: ManagedFile[]; move: boolean };
type Menu = {
  x: number;
  y: number;
  kind: "bin" | "tags" | "actions" | "help" | "paste";
  folder?: FileTarget;
};
type Draft = {
  operation: "rename" | "mkdir" | "trash";
  files: ManagedFile[];
  destination?: FileTarget;
};
type History =
  | { kind: "tags"; tags: FileTag[]; revision: number }
  | { kind: "command"; ids: string[] };
export type FileOperations = ReturnType<typeof useFileOperations>;

export function useFileOperations(
  session: string,
  query: ReturnType<typeof useFilePages>,
  location: FileTarget | null,
  enabled: boolean,
  open: (file: ManagedFile) => void,
) {
  const t = useMessages();
  const client = useQueryClient();
  const tagKey = ["file-tags", session];
  const catalog = useQuery({
    queryKey: tagKey,
    queryFn: ({ signal }) => api.fileTags(session, signal),
    enabled,
    refetchInterval: 5000,
    retry: false,
  });
  const [filter, setFilter] = useState("");
  const [sort, setSort] = useState<"name" | "date" | "size" | "tags">("date");
  const [reverse, setReverse] = useState(true);
  const [multi, setMulti] = useState(false);
  const [keys, setKeys] = useState<Set<string>>(new Set());
  const [clip, setClip] = useState<Clip | null>(null);
  const [draft, setDraft] = useState<Draft | null>(null);
  const [menu, setMenu] = useState<Menu | null>(null);
  const [busy, setBusy] = useState(false);
  const [notice, setNotice] = useState("");
  const history = useRef<{ undo: History[]; redo: History[] }>({ undo: [], redo: [] });
  const pivot = useRef<string | null>(null);
  const pending = useRef(false);
  const scope = location ? identity(location) : "session";
  const scopeRef = useRef(scope);
  const [selectRest, setSelectRest] = useState(false);
  useEffect(() => {
    if (scopeRef.current === scope) return;
    scopeRef.current = scope;
    document
      .querySelector<HTMLElement>("#file-manager-panel [data-file-viewport]")
      ?.focus({ preventScroll: true });
    setKeys(new Set());
    setFilter("");
    setDraft(null);
    setMenu(null);
    setSelectRest(false);
    setMulti(false);
    pivot.current = null;
  }, [scope]);
  useEffect(() => {
    if (!notice) return;
    const timer = setTimeout(() => setNotice(""), 6000);
    return () => clearTimeout(timer);
  }, [notice]);
  const labels = useMemo(() => {
    const index = new Map<string, FileTag[]>();
    for (const tag of catalog.data?.tags ?? [])
      for (const id of tag.members) {
        const group = index.get(id) ?? [];
        group.push(tag);
        index.set(id, group);
      }
    return index;
  }, [catalog.data]);
  const activeFilter = catalog.data?.tags.some((tag) => tag.name === filter) ? filter : "";
  const entries = useMemo(() => {
    const matches = query.entries.filter(
      (f) => !activeFilter || labels.get(f.file_id ?? "")?.some((tag) => tag.name === activeFilter),
    );
    const compare = new Intl.Collator(locale(), { numeric: true }).compare;
    return matches.sort((a, b) => {
      if (a.type !== b.type) return a.type === "directory" ? -1 : 1;
      const diff =
        sort === "date"
          ? a.modified_at - b.modified_at
          : sort === "size"
            ? a.size_bytes - b.size_bytes
            : sort === "tags"
              ? compare(
                  labels.get(a.file_id ?? "")?.[0]?.name ?? "\uffff",
                  labels.get(b.file_id ?? "")?.[0]?.name ?? "\uffff",
                )
              : 0;
      return (reverse ? -1 : 1) * diff || compare(a.name, b.name);
    });
  }, [query.entries, labels, activeFilter, sort, reverse]);
  const selection = useMemo(() => entries.filter((f) => keys.has(identity(f))), [entries, keys]);
  const cut = useMemo(() => new Set(clip?.move ? clip.files.map(identity) : []), [clip]);
  const expand = selectRest || !!(location && (activeFilter || sort !== "date" || !reverse));
  const more = query.loadMore;
  useEffect(() => {
    if (query.error && selectRest) {
      setSelectRest(false);
      setKeys(new Set());
      return;
    }
    if (!enabled || !expand || query.error || query.isFetching) return;
    if (query.hasMore) {
      void more();
      return;
    }
    if (selectRest) {
      setKeys(new Set(entries.map(identity)));
      setSelectRest(false);
    }
  }, [enabled, expand, query.error, query.isFetching, query.hasMore, more, entries, selectRest]);
  function selectAll() {
    if (selectRest || (!query.hasMore && selection.length === entries.length)) {
      setKeys(new Set());
      setSelectRest(false);
      return;
    }
    setKeys(new Set(entries.map(identity)));
    setSelectRest(query.hasMore);
  }
  function choose(file: ManagedFile, range = false, toggle = false) {
    const key = identity(file);
    const base = new Set(toggle ? keys : []);
    const start = entries.findIndex((f) => identity(f) === pivot.current);
    if (range && start >= 0) {
      const end = entries.indexOf(file);
      for (const item of entries.slice(Math.min(start, end), Math.max(start, end) + 1))
        base.add(identity(item));
    } else {
      if (base.has(key)) base.delete(key);
      else base.add(key);
      pivot.current = key;
    }
    setKeys(base);
    setSelectRest(false);
  }
  function stage(move: boolean) {
    if (!selection.length) return;
    document
      .querySelector<HTMLElement>("#file-manager-panel [data-file-viewport]")
      ?.focus({ preventScroll: true });
    setClip({ files: selection, move });
    setMenu(null);
    setMulti(false);
    setKeys(new Set());
  }
  async function refresh() {
    await Promise.all([catalog.refetch(), query.refresh()]);
  }
  async function run(work: () => Promise<void>, transfer = false) {
    if (pending.current) return;
    pending.current = true;
    const panel = document.getElementById("file-manager-panel");
    if (panel?.contains(document.activeElement))
      panel.querySelector<HTMLElement>("[data-file-viewport]")?.focus({ preventScroll: true });
    setBusy(true);
    setNotice("");
    setMenu(null);
    try {
      await work();
    } catch (e) {
      setNotice(
        e instanceof ApiError && e.status === 409
          ? t(transfer ? "manager.busy" : "manager.reload")
          : e instanceof ApiError && e.status === 413
            ? t("manager.limit")
            : t("manager.failed"),
      );
      await refresh();
    } finally {
      pending.current = false;
      setBusy(false);
    }
  }
  type Direction = "undo" | "redo" | undefined;
  function remember(action: History, direction: Direction) {
    const stack = history.current;
    if (direction) stack[direction].pop();
    else stack.redo = [];
    const next = direction === "undo" ? stack.redo : stack.undo;
    next.push(action);
    if (next.length > 20) next.shift();
  }
  function save(tags: FileTag[], direction?: Direction) {
    const before = catalog.data;
    if (!before) return;
    return run(async () => {
      const saved = await api.saveFileTags(session, { revision: before.revision, tags });
      await client.cancelQueries({ queryKey: tagKey });
      client.setQueryData(tagKey, saved);
      remember({ kind: "tags", tags: before.tags, revision: saved.revision }, direction);
      if (direction) {
        const next = history.current[direction].at(-1);
        if (next?.kind === "tags") next.revision = saved.revision;
      }
    });
  }
  function assign(tag?: FileTag) {
    if (!selection.length || !catalog.data) return;
    const ids = new Set(selection.map((f) => f.file_id).filter((id): id is string => !!id));
    if (!ids.size) {
      setNotice(t("manager.failed"));
      return;
    }
    const members = new Set(tag?.members);
    const remove = !tag || [...ids].every((id) => members.has(id));
    return save(
      catalog.data.tags.map((item) => {
        if (tag && item !== tag) return item;
        return {
          ...item,
          members: remove
            ? item.members.filter((id) => !ids.has(id))
            : [...new Set([...item.members, ...ids])],
        };
      }),
    );
  }
  const state = useQuery({
    queryKey: ["file-state", session],
    queryFn: ({ signal }) => api.fileState(session, signal),
    enabled,
    retry: false,
    refetchInterval: 3000,
  });
  const [job, setJob] = useState<FileJob | null>(null);
  const cancelled = useRef(false);
  const active = job ?? state.data?.job;
  const previous = useRef<string | null>(null);
  const stamp = state.data ? `${state.data.revision}:${state.data.upload_revision}` : null;
  useEffect(() => {
    if (!stamp || !enabled || active?.request_id || pending.current) return;
    const changed = previous.current && previous.current !== stamp;
    previous.current = stamp;
    if (changed)
      void client.invalidateQueries({
        predicate: (q) => ["files", "session-files"].includes(String(q.queryKey[0])),
      });
  }, [stamp, enabled, active?.request_id, client]);
  async function reload() {
    await client.resetQueries({ queryKey: ["file-pages"] });
    await Promise.all([
      state.refetch(),
      ...["session-files", "files", "file-tags"].map((key) =>
        client.invalidateQueries({ queryKey: [key] }),
      ),
    ]);
  }
  const upload = useUploads(session, state.data?.uploads ?? {}, setNotice, reload);
  async function issue(body: object) {
    const request_id = commandId();
    const payload = { ...body, request_id };
    let status: FileJob;
    try {
      status = await api.fileCommand(session, payload);
    } catch (e) {
      if (e instanceof ApiError && e.status < 500) throw e;
      status = await api.fileCommand(session, payload);
    }
    let retries = 0;
    while (!status.done) {
      setJob(status);
      await new Promise((resolve) => setTimeout(resolve, 200));
      try {
        status = await api.fileJob(session, request_id, cancelled.current);
        retries = 0;
      } catch (e) {
        if (++retries > 3) throw e;
        if (e instanceof ApiError && e.status === 404)
          status = await api.fileCommand(session, payload);
      }
    }
    setJob(null);
    if (!status.results) throw Error();
    return { id: request_id, results: status.results };
  }
  function perform(
    operation: "rename" | "trash" | "mkdir" | "restore" | "copy" | "move" | "reverse",
    files: ManagedFile[],
    to?: FileTarget,
    value?: string,
    batch?: Clip,
    direction?: Direction,
    originals?: string[],
  ) {
    return run(async () => {
      cancelled.current = false;
      const ids: string[] = [];
      const failed: ManagedFile[] = [];
      let reason = "",
        count = 0,
        failures = 0,
        tagsFailed = false;
      const items =
        operation === "mkdir"
          ? [{ name: value }]
          : operation === "restore"
            ? [{ token: value }]
            : files.map(({ root, path, version }) => ({
                root,
                path,
                version,
                restore_name: operation === "rename" ? value : undefined,
              }));
      let start = 0;
      try {
        for (let i = 0; i < (originals?.length ?? Math.ceil(items.length / 256)); i++) {
          if (cancelled.current) break;
          const part = items.slice(start, start + 256);
          const { id, results } = await issue({
            operation,
            destination: to,
            items: originals ? undefined : part,
            original: originals?.[i],
          });
          if (!originals && results.length !== part.length) throw Error();
          if (results.some((r) => !r.error)) ids.unshift(id);
          results.forEach((result, index) => {
            if (result.error) {
              failures++;
              const file = files[start + index];
              if (file) failed.push(file);
              reason ||= t(`manager.${result.error}`);
            } else {
              count++;
              tagsFailed ||= !!result.tags_failed;
            }
          });
          start += part.length;
        }
        setNotice(
          cancelled.current
            ? t("manager.stopped", { n: count })
            : failures
              ? failed.length
                ? `${t("manager.partial", { n: failures, name: failed[0]?.name })} · ${reason}`
                : reason
              : tagsFailed
                ? t("manager.tagsFailed")
                : operation === "move" || operation === "copy"
                  ? t("manager.complete", { n: count })
                  : quantity("manager.processed", count),
        );
      } finally {
        if (ids.length) remember({ kind: "command", ids }, direction);
        if (batch?.move && batch.files === clip?.files) {
          const remaining = failed.concat(files.slice(start));
          setClip(remaining.length ? { files: remaining, move: true } : null);
        }
        setJob(null);
        setKeys(new Set());
        setMulti(false);
        await reload();
      }
    }, true);
  }
  function transfer(to: FileTarget, batch = clip) {
    if (batch?.files.length)
      return perform(batch.move ? "move" : "copy", batch.files, to, undefined, batch);
  }
  function edit(operation: Draft["operation"], to = location) {
    setMenu(null);
    if (pending.current || selectRest) return;
    if (operation === "mkdir" && to) {
      setDraft({ operation, files: [], destination: { root: to.root, path: to.path } });
    } else if (
      (operation === "rename" && selection.length === 1) ||
      (operation === "trash" && selection.length)
    ) {
      setDraft({ operation, files: selection });
    }
  }
  function finishEdit(name?: string) {
    if (!draft || pending.current) return;
    const { operation, files, destination } = draft;
    setDraft(null);
    void perform(operation, files, destination, name);
  }
  function stop() {
    cancelled.current = true;
    if (active?.request_id)
      void api
        .fileJob(session, active.request_id, true)
        .catch(() => setNotice(t("manager.failed")));
  }
  function revert(direction: "undo" | "redo") {
    const item = history.current[direction].at(-1);
    if (!item) return;
    if (item.kind === "command")
      return perform("reverse", [], undefined, undefined, undefined, direction, item.ids);
    if (catalog.data?.revision !== item.revision) {
      setNotice(t("manager.reload"));
      history.current = { undo: [], redo: [] };
      return;
    }
    return save(item.tags, direction);
  }
  function openMenu(
    kind: Menu["kind"],
    element: Element,
    file?: ManagedFile,
    point?: { clientX: number; clientY: number },
  ) {
    if (file && !keys.has(identity(file))) choose(file);
    const r = element.getBoundingClientRect();
    setMenu({
      kind,
      x: point ? point.clientX + 245 : r.right,
      y: point?.clientY ?? r.bottom,
      folder: file?.type === "directory" ? file : undefined,
    });
  }
  function keyboard(e: KeyboardEvent) {
    if (
      !enabled ||
      e.defaultPrevented ||
      (e.target as Element).closest("input,select,textarea,[contenteditable]")
    )
      return;
    const mod = e.metaKey || e.ctrlKey,
      key = e.key.toLowerCase();
    if ((selectRest || busy) && key !== "escape") return;
    if (key === "escape") {
      if (menu) setMenu(null);
      else if (clip) setClip(null);
      else {
        setKeys(new Set());
        setMulti(false);
        setSelectRest(false);
      }
    } else if (mod && key === "a") {
      setMenu(null);
      selectAll();
    } else if (key === "f2" && selection.length === 1) edit("rename");
    else if ((key === "delete" || (mod && key === "backspace")) && selection.length) edit("trash");
    else if (mod && e.shiftKey && key === "n" && location) edit("mkdir");
    else if (mod && key === "z") void revert(e.shiftKey ? "redo" : "undo");
    else if (mod && (key === "c" || key === "x") && selection.length) stage(key === "x");
    else if (mod && key === "v" && clip) {
      const destination = menu?.folder ?? location;
      if (destination) void transfer(destination, e.altKey ? { ...clip, move: true } : clip);
    } else if (e.ctrlKey && /^[0-7]$/.test(key) && selection.length) {
      const tag = catalog.data?.tags[Number(key) - 1];
      if (tag || key === "0") void assign(tag);
    } else if (key === "t" && selection.length && !mod) openMenu("actions", e.target as Element);
    else if (key === "?") openMenu("help", e.target as Element);
    else return;
    e.preventDefault();
    e.stopPropagation();
  }
  return {
    catalog,
    open,
    edit,
    draft,
    setDraft,
    finishEdit,
    upload,
    stop,
    active,
    state: state.data,
    restore: (id: string) => perform("restore", [], undefined, id),
    total: activeFilter ? entries.length : (query.total ?? entries.length),
    labels,
    entries,
    filter: activeFilter,
    setFilter,
    sort,
    setSort,
    reverse,
    setReverse,
    multi,
    setMulti,
    keys,
    setKeys,
    selection,
    choose,
    selectAll,
    selectRest,
    clip,
    setClip,
    stage,
    cut,
    menu,
    setMenu,
    openMenu,
    busy,
    notice,
    refresh,
    save,
    assign,
    transfer,
    revert,
    history: history.current,
    keyboard,
    location,
  };
}
