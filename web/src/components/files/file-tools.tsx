import {
  ArrowDown,
  ArrowUp,
  Check,
  ChevronDown,
  ClipboardPaste,
  Copy,
  Eraser,
  FolderOpen,
  FolderPlus,
  ListChecks,
  ListFilter,
  type LucideIcon,
  Minus,
  Pencil,
  Redo2,
  RefreshCw,
  Scissors,
  Tag,
  Tags,
  Trash2,
  Undo2,
  Upload,
  X,
} from "lucide-react";
import { useEffect, useLayoutEffect, useRef, useState } from "react";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { MenuAction } from "@/components/ui/menu-action";
import { NativeSelect } from "@/components/ui/native-select";
import { quantity, useMessages } from "@/i18n";
import type { FileTag } from "@/lib/files";
import { formatBytes } from "@/lib/utils";
import type { FileOperations } from "./use-file-operations";

const colors = ["#de514b", "#ed8c32", "#dfb330", "#32a675", "#458bd8", "#9764d4", "#85918c"];
const colorNames = [
  "manager.red",
  "manager.orange",
  "manager.yellow",
  "manager.green",
  "manager.blue",
  "manager.purple",
  "manager.gray",
] as const;
export function FileHistory({ op }: { op: FileOperations }) {
  const t = useMessages();
  return (
    <>
      {(["undo", "redo"] as const).map((action) => (
        <Button
          key={action}
          variant="ghost"
          size="icon-compact"
          className="text-muted-foreground disabled:bg-transparent disabled:opacity-40"
          title={t(`manager.${action}`)}
          aria-label={t(`manager.${action}`)}
          disabled={op.busy || !op.history[action].length}
          onClick={() => void op.revert(action)}
        >
          {action === "undo" ? <Undo2 /> : <Redo2 />}
        </Button>
      ))}
      <Button
        className="fm-multi"
        variant={op.multi ? "secondary" : "ghost"}
        size="compact"
        aria-pressed={op.multi}
        onClick={() => {
          op.setMulti(!op.multi);
          op.setKeys(new Set());
        }}
      >
        {t(op.multi ? "manager.done" : "manager.multi")}
      </Button>
      <Button
        size="icon-compact"
        variant="ghost"
        title={t("manager.manageTags")}
        aria-label={t("manager.manageTags")}
        onClick={(e) => op.openMenu("tags", e.currentTarget)}
      >
        <Tags />
      </Button>
    </>
  );
}
function Transfers({ op }: { op: FileOperations }) {
  const t = useMessages();
  const { upload, active } = op;
  const current = upload.current;
  return (
    <>
      <Input
        hidden
        type="file"
        multiple
        ref={upload.picker}
        onChange={(e) => {
          if (e.target.files) upload.selected(e.target.files);
          e.target.value = "";
        }}
      />
      {active?.request_id && (
        <div className="flex items-center gap-2 border-b px-3 text-xs">
          <span className="mr-auto">
            {t("manager.working")} {active.completed} · {formatBytes(active.bytes ?? 0)}
          </span>
          <Button variant="ghost" size="compact" onClick={op.stop}>
            {t("manager.cancel")}
          </Button>
        </div>
      )}
      {current && (
        <div className="flex items-center gap-1 border-b px-3 py-1 text-xs">
          <div className="min-w-0 flex-1">
            <div className="truncate">
              {current.file.name} · {formatBytes(current.offset)} / {formatBytes(current.file.size)}
            </div>
            <progress
              className="h-1 w-full accent-primary"
              max={current.file.size || 1}
              value={current.offset}
            />
          </div>
          <Button
            size="compact"
            variant="ghost"
            onClick={() => (current.paused ? void upload.resume() : upload.pause())}
          >
            {t(current.paused ? "manager.resume" : "manager.pause")}
          </Button>
          {current.paused && (
            <Button variant="ghost" size="compact" onClick={() => void upload.cancel(current.id)}>
              {t("manager.cancel")}
            </Button>
          )}
        </div>
      )}
      {Object.entries(op.state?.uploads ?? {})
        .filter(([id]) => id !== current?.id)
        .map(([id, u]) => (
          <div key={id} className="flex items-center gap-1 border-b px-3 py-1 text-xs">
            <span className="min-w-0 flex-1 truncate">
              {u.name} · {formatBytes(u.offset)}
            </span>
            <Button variant="ghost" size="compact" onClick={() => upload.pick(u, id)}>
              {t("manager.reselect")}
            </Button>
            <Button variant="ghost" size="compact" onClick={() => void upload.cancel(id)}>
              {t("manager.cancel")}
            </Button>
          </div>
        ))}
    </>
  );
}

export function FileTools({ op }: { op: FileOperations }) {
  const t = useMessages();
  const tag = op.catalog.data?.tags.find((item) => item.name === op.filter);
  return (
    <>
      <div className="fm-filters">
        <Button
          size="compact"
          className="max-w-1/2"
          aria-pressed={!!tag}
          variant={tag ? "secondary" : "ghost"}
          onClick={(e) => (tag ? op.setFilter("") : op.openMenu("tags", e.currentTarget))}
        >
          {tag ? (
            <>
              <span className="size-2 shrink-0 rounded-full" style={{ background: tag.color }} />
              <span className="truncate">{tag.name}</span>
              <X />
            </>
          ) : (
            <>
              <ListFilter />
              {t("manager.allTags")}
              <ChevronDown />
            </>
          )}
        </Button>
        <NativeSelect
          aria-label={t("manager.sort")}
          className="ml-auto h-auto min-w-0 border-0 bg-card p-1 text-inherit shadow-none"
          value={op.sort}
          onChange={(e) => op.setSort(e.target.value as typeof op.sort)}
        >
          {(["date", "name", "size", "tags"] as const).map((key) => (
            <option key={key} value={key}>
              {t(`manager.${key}`)}
            </option>
          ))}
        </NativeSelect>
        <Button
          variant="ghost"
          size="icon-compact"
          aria-label={t("manager.reverse")}
          onClick={() => op.setReverse(!op.reverse)}
        >
          {op.reverse ? <ArrowDown /> : <ArrowUp />}
        </Button>
      </div>
      <Transfers op={op} />
      {op.clip && (
        <div className="flex items-center gap-1 bg-accent px-3 py-1 text-xs">
          <span className="mr-auto">
            {t(op.clip.move ? "manager.cutting" : "manager.copied", { n: op.clip.files.length })}
          </span>
          {op.location && (
            <Button
              size="compact"
              variant="ghost"
              disabled={op.busy}
              onClick={() => op.location && void op.transfer(op.location)}
            >
              {t("manager.paste")}
            </Button>
          )}
          <Button
            variant="ghost"
            size="icon-compact"
            aria-label={t("manager.cancel")}
            onClick={() => op.setClip(null)}
          >
            <X />
          </Button>
        </div>
      )}
      {((op.busy && !op.active?.request_id) || op.notice || op.selectRest) && (
        <div role="status" className="break-words bg-muted px-4 py-2 text-xs">
          {op.busy || op.selectRest ? t("manager.working") : op.notice}
        </div>
      )}
    </>
  );
}
export function FileFooter({ op }: { op: FileOperations }) {
  const t = useMessages();
  const n = op.selection.length;
  return (
    <>
      {" "}
      <footer className="fm-footer">
        <span className="mr-auto" aria-live="polite">
          {n ? t("manager.selected", { n, total: op.total }) : quantity("manager.total", op.total)}
        </span>
        <Button size="compact" variant="ghost" disabled={!op.entries.length} onClick={op.selectAll}>
          {t(n && n === op.entries.length ? "manager.none" : "manager.all")}
        </Button>
        <Button
          className="fm-batch"
          size="compact"
          variant="ghost"
          disabled={!n || op.busy || op.selectRest}
          onClick={(e) => op.openMenu("actions", e.currentTarget)}
        >
          {t(n > 1 ? "manager.batchTags" : "manager.tags")}
        </Button>
        <Button
          size="compact"
          variant="ghost"
          onClick={(e) => op.openMenu("help", e.currentTarget)}
        >
          {t("manager.help")}
        </Button>
      </footer>
      {op.menu && <FileMenu op={op} />}
    </>
  );
}

function FileAction({
  icon: Icon,
  label,
  shortcut,
  onClick,
  destructive = false,
  disabled = false,
}: {
  icon: LucideIcon;
  label: string;
  shortcut?: string;
  onClick: () => void;
  destructive?: boolean;
  disabled?: boolean;
}) {
  return (
    <MenuAction
      disabled={disabled}
      onClick={onClick}
      className={destructive ? "text-destructive hover:text-destructive" : undefined}
    >
      <Icon aria-hidden="true" />
      <span className="flex-1">{label}</span>
      {shortcut && (
        <span
          aria-hidden="true"
          className="font-sans text-caption font-normal text-muted-foreground"
        >
          {shortcut}
        </span>
      )}
    </MenuAction>
  );
}

function FileMenu({ op }: { op: FileOperations }) {
  const t = useMessages();
  const menu = op.menu;
  const panel = useRef<HTMLDivElement>(null);
  const [removing, setRemoving] = useState(false);
  const [editing, setEditing] = useState<FileTag | null | undefined>();
  const [name, setName] = useState("");
  const [color, setColor] = useState(colors[0] ?? "#de514b");
  const close = op.setMenu;
  useEffect(() => {
    const click = (e: PointerEvent) => {
      if (!panel.current?.contains(e.target as Node)) close(null);
    };
    const handleEscape = (e: globalThis.KeyboardEvent) => {
      if (e.key === "Escape") close(null);
    };
    document.addEventListener("pointerdown", click);
    document.addEventListener("keydown", handleEscape);
    return () => {
      document.removeEventListener("pointerdown", click);
      document.removeEventListener("keydown", handleEscape);
    };
  }, [close]);
  useLayoutEffect(() => {
    const el = panel.current;
    if (!el || !menu) return;
    el.style.top = `${Math.max(8, Math.min(innerHeight - el.offsetHeight - 8, menu.y + 4))}px`;
    el.style.left = `${Math.max(8, Math.min(innerWidth - el.offsetWidth - 8, menu.x - el.offsetWidth))}px`;
    if (removing) el.querySelector("button")?.focus();
    else if (editing !== undefined) el.querySelector("input")?.focus();
    else if (menu.kind === "actions" || menu.kind === "paste") el.focus({ preventScroll: true });
    else el.querySelector("button")?.focus({ preventScroll: true });
  }, [menu, editing, removing]);
  if (!menu) return null;
  const tags = op.catalog.data?.tags ?? [];
  const actions = menu.kind === "actions";
  const mac = /mac/i.test(navigator.platform);
  const mod = mac ? "⌘" : "Ctrl+";
  const ctrl = mac ? "⌃" : "Ctrl+";
  const to = menu.folder ?? op.location;
  const selected = new Set(op.selection.map((f) => f.file_id));
  return (
    <div
      ref={panel}
      tabIndex={-1}
      onKeyDown={(e) => {
        if (editing !== undefined || (!actions && menu.kind !== "paste")) return;
        const menuElement = e.currentTarget;
        if (e.key === "Enter" && e.target === menuElement) {
          e.preventDefault();
          menuElement.querySelector<HTMLButtonElement>("button:not(:disabled)")?.click();
          return;
        }
        if (!["ArrowUp", "ArrowDown", "Home", "End"].includes(e.key) || e.metaKey || e.ctrlKey)
          return;
        e.preventDefault();
        const buttons = Array.from(
          menuElement.querySelectorAll<HTMLButtonElement>("button:not(:disabled)"),
        );
        const index = buttons.indexOf(document.activeElement as HTMLButtonElement);
        const last = buttons.length - 1;
        const next =
          e.key === "Home"
            ? 0
            : e.key === "End"
              ? last
              : e.key === "ArrowUp"
                ? index <= 0
                  ? last
                  : index - 1
                : (index + 1) % buttons.length;
        buttons[next]?.focus();
      }}
      role="dialog"
      aria-label={t("manager.menu")}
      className="fm-popup fixed z-50 max-h-[85dvh] w-[245px] max-w-[95vw] overflow-auto rounded-xl border bg-card p-[7px] text-detail outline-none"
    >
      {editing === undefined && (actions || menu.kind === "tags") && (
        <div className="truncate px-2 py-[5px] text-xs text-muted-foreground">
          {actions
            ? op.selection.length === 1
              ? op.selection[0]?.name
              : t("manager.assignTags", { n: op.selection.length })
            : t("manager.filterTags")}
        </div>
      )}
      {menu.kind === "bin" ? (
        <div>
          <h3 className="p-2 font-medium">{t("manager.bin")}</h3>
          {!Object.keys(op.state?.trash ?? {}).length && (
            <p className="p-2 text-muted-foreground">{t("manager.empty")}</p>
          )}
          {Object.entries(op.state?.trash ?? {})
            .reverse()
            .map(([id, item]) => (
              <div key={id} className="flex items-center gap-1 py-1">
                <span className="flex-1 truncate" title={item.from}>
                  {item.from}
                </span>
                <Button
                  variant="secondary"
                  size="compact"
                  disabled={op.busy}
                  onClick={() => void op.restore(id)}
                >
                  {t("manager.restore")}
                </Button>
              </div>
            ))}
        </div>
      ) : menu.kind === "help" ? (
        <p className="p-2 text-xs leading-6">{t("manager.tips")}</p>
      ) : removing && editing ? (
        <div className="space-y-3 p-1">
          <p className="break-words">{t("manager.confirm", { name: editing.name })}</p>
          <div className="flex justify-end gap-2">
            <Button size="compact" variant="ghost" onClick={() => setRemoving(false)}>
              {t("manager.cancel")}
            </Button>
            <Button
              size="compact"
              variant="ghost"
              className="text-destructive"
              onClick={() => void op.save(tags.filter((tag) => tag.name !== editing.name))}
            >
              {t("manager.remove")}
            </Button>
          </div>
        </div>
      ) : editing !== undefined ? (
        <form
          className="space-y-3 p-1"
          onSubmit={(e) => {
            e.preventDefault();
            const tag = {
              name: name.trim(),
              color,
              members: editing?.members ?? [
                ...new Set(op.selection.flatMap((f) => (actions && f.file_id ? [f.file_id] : []))),
              ],
            };
            void op.save(
              editing ? tags.map((x) => (x.name === editing.name ? tag : x)) : [...tags, tag],
            );
          }}
        >
          <Input
            density="inline"
            className="w-full rounded border bg-background p-2"
            maxLength={24}
            required
            value={name}
            onChange={(e) => setName(e.target.value)}
            placeholder={t("manager.tagName")}
            aria-label={t("manager.tagName")}
          />
          <div className="flex justify-between">
            {colors.map((c, index) => (
              <button
                type="button"
                key={c}
                aria-label={t(colorNames[index])}
                aria-pressed={color === c}
                style={{ background: c }}
                className="grid size-6 place-items-center rounded-full text-white"
                onClick={() => setColor(c)}
              >
                {color === c && <Check className="size-4" />}
              </button>
            ))}
          </div>
          <div className="flex justify-end gap-2">
            {editing && (
              <Button
                variant="ghost"
                size="compact"
                type="button"
                className="mr-auto text-destructive"
                onClick={() => setRemoving(true)}
              >
                {t("manager.remove")}
              </Button>
            )}
            <Button
              variant="ghost"
              size="compact"
              type="button"
              onClick={() => setEditing(undefined)}
            >
              {t("manager.cancel")}
            </Button>
            <Button
              size="compact"
              disabled={
                !name.trim() || tags.some((tag) => tag !== editing && tag.name === name.trim())
              }
            >
              {t("manager.save")}
            </Button>
          </div>
        </form>
      ) : (
        <>
          {actions && (
            <div className="mb-1 border-b pb-1">
              {op.selection.length === 1 && (
                <>
                  <FileAction
                    icon={FolderOpen}
                    label={t("manager.open")}
                    shortcut={mac ? "↩" : "Enter"}
                    onClick={() => {
                      const file = op.selection[0];
                      close(null);
                      if (file) op.open(file);
                    }}
                  />
                  <FileAction
                    icon={Pencil}
                    label={t("manager.rename")}
                    shortcut="F2"
                    onClick={() => op.edit("rename")}
                  />
                  <hr className="my-1" />
                </>
              )}
              <FileAction
                icon={Copy}
                label={t("manager.copy")}
                shortcut={`${mod}C`}
                onClick={() => op.stage(false)}
              />
              <FileAction
                icon={Scissors}
                label={t("manager.cut")}
                shortcut={`${mod}X`}
                onClick={() => op.stage(true)}
              />
              {op.clip && to && (
                <FileAction
                  icon={ClipboardPaste}
                  label={t("manager.paste")}
                  shortcut={`${mod}V`}
                  onClick={() => void op.transfer(to)}
                />
              )}
            </div>
          )}
          {menu.kind === "paste" ? (
            <>
              {to && (
                <>
                  <FileAction
                    icon={FolderPlus}
                    label={t("manager.mkdir")}
                    shortcut={mac ? "⇧⌘N" : "Ctrl+Shift+N"}
                    onClick={() => op.edit("mkdir", to)}
                  />
                  <FileAction
                    icon={Upload}
                    label={t("manager.upload")}
                    onClick={() => {
                      close(null);
                      op.upload.pick(to);
                    }}
                  />
                  {op.clip && (
                    <FileAction
                      icon={ClipboardPaste}
                      label={t("manager.paste")}
                      shortcut={`${mod}V`}
                      onClick={() => void op.transfer(to)}
                    />
                  )}
                  <hr className="my-1" />
                </>
              )}
              <FileAction
                icon={ListChecks}
                label={t("manager.all")}
                shortcut={`${mod}A`}
                onClick={() => {
                  close(null);
                  op.selectAll();
                }}
              />
              <FileAction
                icon={RefreshCw}
                label={t("manager.refresh")}
                onClick={() => {
                  close(null);
                  void op.refresh();
                }}
              />
            </>
          ) : op.catalog.isError ? (
            <Button size="compact" variant="ghost" onClick={() => void op.catalog.refetch()}>
              {t("manager.tagError")}
            </Button>
          ) : (
            <>
              {tags.map((tag, index) => {
                const count = tag.members.filter((id) => selected.has(id)).length;
                const on = actions ? count === selected.size : tag.name === op.filter;
                return (
                  <div key={tag.name} className="flex items-center">
                    <Button
                      size="sm"
                      variant="ghost"
                      aria-pressed={actions && count && !on ? "mixed" : on}
                      className="min-w-0 flex-1 justify-start"
                      onClick={() => {
                        if (actions) void op.assign(tag);
                        else {
                          op.setKeys(new Set());
                          op.setFilter(tag.name);
                          close(null);
                        }
                      }}
                    >
                      <span
                        className="size-2.5 shrink-0 rounded-full"
                        style={{ background: tag.color }}
                      />
                      <span className="truncate">{tag.name}</span>
                      {on ? (
                        <Check className="ml-auto" />
                      ) : actions && count > 0 ? (
                        <Minus className="ml-auto" />
                      ) : null}
                    </Button>
                    {actions && index < 7 && (
                      <span
                        aria-hidden="true"
                        className="font-sans text-caption font-normal text-muted-foreground"
                      >
                        {ctrl}
                        {index + 1}
                      </span>
                    )}
                    <Button
                      size="icon-compact"
                      variant="ghost"
                      aria-label={t("manager.edit")}
                      onClick={() => {
                        setEditing(tag);
                        setName(tag.name);
                        setColor(tag.color);
                      }}
                    >
                      <Pencil />
                    </Button>
                  </div>
                );
              })}
              <FileAction
                icon={Tag}
                label={t("manager.newTag")}
                disabled={!op.catalog.data || tags.length >= 64}
                onClick={() => {
                  setName("");
                  setEditing(null);
                }}
              />
              {actions && (
                <FileAction
                  icon={Eraser}
                  label={t("manager.clear")}
                  shortcut={`${ctrl}0`}
                  onClick={() => void op.assign()}
                />
              )}
            </>
          )}
          {(menu.kind === "paste" || actions) && (
            <div className="mt-1 border-t pt-1">
              {actions && op.location && (
                <>
                  <FileAction
                    icon={FolderPlus}
                    label={t("manager.mkdir")}
                    shortcut={mac ? "⇧⌘N" : "Ctrl+Shift+N"}
                    onClick={() => op.edit("mkdir")}
                  />
                  <FileAction
                    icon={Upload}
                    label={t("manager.upload")}
                    onClick={() => {
                      close(null);
                      if (op.location) op.upload.pick(op.location);
                    }}
                  />
                </>
              )}
              <FileAction
                icon={Trash2}
                label={t("manager.bin")}
                onClick={() => close({ ...menu, kind: "bin" })}
              />
            </div>
          )}
          {actions && (
            <div className="mt-1 border-t pt-1">
              <FileAction
                destructive
                icon={Trash2}
                label={t("manager.trash")}
                shortcut={mac ? "⌘⌫" : "Del"}
                onClick={() => op.edit("trash")}
              />
            </div>
          )}
        </>
      )}
    </div>
  );
}

export function FileEditRow({
  op,
  draft,
}: {
  op: FileOperations;
  draft: NonNullable<FileOperations["draft"]>;
}) {
  const t = useMessages();
  const { operation, files } = draft;
  const trash = operation === "trash";
  const form = useRef<HTMLFormElement>(null);
  const setDraft = op.setDraft;
  useEffect(() => {
    function outside(e: Event) {
      if (!form.current?.contains(e.target as Node)) setDraft(null);
    }
    document.addEventListener("pointerdown", outside);
    document.addEventListener("focusin", outside);
    return () => {
      document.removeEventListener("pointerdown", outside);
      document.removeEventListener("focusin", outside);
    };
  }, [setDraft]);
  const initial = operation === "rename" ? (files[0]?.name ?? "") : t("manager.mkdir");
  const [value, setValue] = useState(initial);
  const input = useRef<HTMLInputElement>(null);
  const cancel = useRef<HTMLButtonElement>(null);
  const name = value.trim();
  const valid =
    trash ||
    (name &&
      name !== "." &&
      name !== ".." &&
      !/[\\/]/.test(name) &&
      new TextEncoder().encode(name).length <= 255 &&
      (operation !== "rename" || name !== initial));
  const Icon = trash ? Trash2 : operation === "mkdir" ? FolderPlus : Pencil;
  useLayoutEffect(() => {
    if (!input.current) {
      cancel.current?.focus();
      return;
    }
    input.current.focus();
    const dot = files[0]?.type === "file" ? initial.lastIndexOf(".") : -1;
    input.current.setSelectionRange(0, dot > 0 ? dot : initial.length);
  }, [initial, files]);
  function dismiss() {
    op.setDraft(null);
    document
      .querySelector<HTMLElement>("#file-manager-panel [data-file-viewport]")
      ?.focus({ preventScroll: true });
  }
  return (
    <form
      className="mx-2 mb-1 flex min-h-11 items-center gap-1 rounded-lg bg-muted px-2 py-1 text-detail"
      ref={form}
      onKeyDown={(e) => {
        e.stopPropagation();
        if (e.nativeEvent.isComposing) return;
        if (e.key === "Escape") {
          e.preventDefault();
          dismiss();
        }
      }}
      onSubmit={(e) => {
        e.preventDefault();
        if (valid) op.finishEdit(trash ? undefined : name);
      }}
    >
      <Icon className="mr-1 size-4 shrink-0 text-muted-foreground" />
      {trash ? (
        <span className="min-w-0 flex-1">{quantity("manager.trashConfirm", files.length)}</span>
      ) : (
        <Input
          density="inline"
          ref={input}
          aria-label={t(`manager.${operation}`)}
          className="h-8 min-w-0 flex-1 rounded border border-primary bg-card px-2 focus:outline-none"
          value={value}
          onChange={(e) => setValue(e.target.value)}
        />
      )}
      <button
        type="submit"
        className={
          trash
            ? "rounded p-1 text-destructive hover:bg-card"
            : "rounded p-1.5 text-primary hover:bg-card disabled:opacity-40"
        }
        disabled={!valid || op.busy}
        aria-label={t(trash ? "manager.trash" : "manager.save")}
      >
        {trash ? t("manager.trash") : <Check className="size-4" />}
      </button>
      <button
        type="button"
        ref={cancel}
        className="rounded p-1.5 text-muted-foreground hover:bg-card"
        onClick={dismiss}
        aria-label={t("manager.cancel")}
      >
        <X className="size-4" />
      </button>
    </form>
  );
}
