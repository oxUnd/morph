import {
  AlignCenter,
  ChevronDown,
  FileInput,
  FolderOpen,
  Group,
  Image as ImageIcon,
  Layers,
  Lock,
  MoreHorizontal,
  Music2,
  Plus,
  Redo2,
  Sparkles,
  StickyNote,
  Trash2,
  Type,
  Undo2,
  Ungroup,
  Unlock,
  Upload,
  Video,
} from "lucide-react";
import { type ReactNode, useRef, useState } from "react";
import { errorMessage } from "@/lib/api";
import { getAuthSnapshot } from "@/lib/auth";
import {
  bounds,
  CANVAS_LIMIT,
  type CanvasDocument,
  type CanvasItem,
  canvasSchema,
  canvasSelection,
} from "@/lib/canvas";
import type { CanvasStore } from "@/lib/canvas-store";
import { CanvasButton as Button } from "./canvas-button";
import { CanvasMenu, CanvasMenuAction, CanvasMenuHeading } from "./canvas-menu";

export function appendCanvas(
  current: CanvasDocument,
  source: CanvasDocument,
  template = false,
): CanvasDocument {
  const ids = new Map<string, string>(source.items.map((item) => [item.id, crypto.randomUUID()]));
  const rect = bounds(current.items);
  const origin = bounds(source.items);
  const dx = rect ? rect.x + rect.width + 48 - (origin?.x ?? 0) : 0;
  const items = source.items.map((item) => ({
    ...item,
    id: ids.get(item.id) as string,
    x: Math.max(-100_000, Math.min(100_000, item.x + dx)),
    group: item.group ? ids.get(item.group) : undefined,
    provenance: item.provenance
      ? { ...item.provenance, parent_id: ids.get(item.provenance.parent_id ?? "") }
      : undefined,
    ...(item.kind === "generation"
      ? {
          status: template || item.status === "running" ? ("stale" as const) : item.status,
          run_turn_id: undefined,
          fingerprint: undefined,
          output_ids: item.output_ids?.map((id) => ids.get(id)).filter((id): id is string => !!id),
          versions: template
            ? undefined
            : item.versions?.map((version) => ({
                ...version,
                file_id: version.file_id
                  ? (ids.get(version.file_id) ?? crypto.randomUUID())
                  : undefined,
              })),
          active_version: template ? undefined : item.active_version,
          final_version: template ? undefined : item.final_version,
          output_text: template ? undefined : item.output_text,
        }
      : {}),
  }));
  return canvasSchema.parse({
    ...current,
    items: [...current.items, ...items],
    edges: [
      ...(current.edges ?? []),
      ...(source.edges ?? []).map((edge) => ({
        ...edge,
        id: crypto.randomUUID(),
        source: ids.get(edge.source),
        target: ids.get(edge.target),
      })),
    ],
  });
}

type InsertKind = "note" | "frame" | "text" | "image" | "video" | "audio";
interface StudioProps {
  store: CanvasStore;
  selected: string[];
  onSelect: (ids: string[]) => void;
  onFit: () => void;
  onError: (error: string) => void;
}

function addItem(store: CanvasStore, kind: InsertKind, selected: string[] = [], group = false) {
  const items = store.getSnapshot().document.items;
  if (items.length >= CANVAS_LIMIT)
    throw new Error(`A canvas can contain up to ${CANVAS_LIMIT} items.`);
  const rect = bounds(group ? items.filter((item) => selected.includes(item.id)) : items);
  if (group && rect && (rect.width > 2352 || rect.height > 2328))
    throw new Error("This selection is too large for one frame. Group a smaller selection.");
  const id = crypto.randomUUID();
  const geometry = {
    id,
    x:
      group && rect
        ? Math.max(-100_000, rect.x - 24)
        : Math.min(100_000, rect ? rect.x + rect.width + 48 : 0),
    y: group && rect ? Math.max(-100_000, rect.y - 48) : (rect?.y ?? 0),
    width: group && rect ? rect.width + 48 : kind === "frame" ? 600 : kind === "note" ? 280 : 360,
    height: group && rect ? rect.height + 72 : kind === "frame" ? 400 : kind === "note" ? 220 : 440,
  };
  const item: CanvasItem =
    kind === "frame"
      ? { ...geometry, kind, title: "Untitled frame" }
      : kind === "note"
        ? { ...geometry, kind, text: "" }
        : { ...geometry, kind: "generation", modality: kind, prompt: "", status: "idle" };
  store.edit([
    ...items.map((item) => (group && selected.includes(item.id) ? { ...item, group: id } : item)),
    item,
  ]);
  return id;
}

export function CanvasStudio({
  store,
  selected,
  onSelect,
  onFit,
  onError,
  onUpload,
  onFiles,
  filesDisabled,
  uploading,
}: StudioProps & {
  onUpload: () => void;
  onFiles: () => void;
  filesDisabled: boolean;
  uploading: boolean;
}) {
  const state = store.getSnapshot();
  const [open, setOpen] = useState(false);
  const [tab, setTab] = useState<"add" | "templates">("add");
  const [name, setName] = useState("");
  const inserted = useRef(false);
  const key = `morph.canvas.templates.${getAuthSnapshot().username ?? "local"}`;
  const [templates, setTemplates] = useState<{ name: string; document: CanvasDocument }[]>(() => {
    try {
      const values: unknown = JSON.parse(localStorage.getItem(key) ?? "[]");
      return Array.isArray(values)
        ? values.flatMap((value) => {
            const parsed = canvasSchema.safeParse(value?.document);
            return parsed.success && typeof value.name === "string"
              ? [{ name: value.name, document: parsed.data }]
              : [];
          })
        : [];
    } catch {
      return [];
    }
  });
  const readonly = !state.ready || state.role === "viewer";
  function add(kind: InsertKind) {
    try {
      inserted.current = kind !== "note" && kind !== "frame";
      onSelect([addItem(store, kind)]);
      setOpen(false);
      onFit();
    } catch (error) {
      onError(errorMessage(error));
    }
  }
  function saveTemplates(next: typeof templates) {
    localStorage.setItem(key, JSON.stringify(next));
    setTemplates(next);
  }
  return (
    <CanvasMenu
      label="Add to canvas"
      open={open}
      onOpenChange={setOpen}
      onCloseAutoFocus={(event) => {
        if (inserted.current) event.preventDefault();
        inserted.current = false;
      }}
      trigger={
        <Button
          size="sm"
          variant="secondary"
          disabled={readonly}
          aria-label="Add to canvas"
          className="gap-1.5"
        >
          <Plus />
          <span className="hidden @min-[480px]/canvas:inline">Add</span>
          <ChevronDown className="hidden size-3 @min-[480px]/canvas:inline" />
        </Button>
      }
    >
      <div className="mb-2 flex gap-1 rounded-lg bg-muted p-1">
        <Button
          size="sm"
          variant={tab === "add" ? "outline" : "ghost"}
          className="flex-1"
          aria-pressed={tab === "add"}
          onClick={() => setTab("add")}
        >
          Create
        </Button>
        <Button
          size="sm"
          variant={tab === "templates" ? "outline" : "ghost"}
          className="flex-1"
          aria-pressed={tab === "templates"}
          onClick={() => setTab("templates")}
        >
          Templates
        </Button>
      </div>
      {tab === "add" ? (
        <>
          <CanvasMenuHeading>Generate with Morph</CanvasMenuHeading>
          <div className="grid grid-cols-2 gap-1 p-1">
            {(
              [
                { kind: "image", icon: ImageIcon, label: "Image" },
                { kind: "video", icon: Video, label: "Video" },
                { kind: "audio", icon: Music2, label: "Audio" },
                { kind: "text", icon: Type, label: "Text" },
              ] as const
            ).map(({ kind, icon: Icon, label }) => (
              <Button
                key={kind}
                variant="ghost"
                className="h-12 flex-col gap-1 rounded-md bg-muted/40 text-[11px] [&_svg]:size-4"
                aria-label={`Add ${kind} generation node`}
                onClick={() => add(kind)}
              >
                <Icon className="size-5 text-primary" />
                {label}
              </Button>
            ))}
          </div>
          <CanvasMenuHeading>Collect & organize</CanvasMenuHeading>
          <CanvasMenuAction icon={StickyNote} onClick={() => add("note")} label="Add note">
            Note
          </CanvasMenuAction>
          <CanvasMenuAction icon={Layers} onClick={() => add("frame")} label="Add frame">
            Frame
          </CanvasMenuAction>
          <div className="my-1 border-t border-border" />
          <CanvasMenuAction
            icon={Upload}
            onClick={onUpload}
            disabled={filesDisabled || uploading}
            label="Upload canvas files"
          >
            Upload files
          </CanvasMenuAction>
          <CanvasMenuAction
            icon={FolderOpen}
            onClick={onFiles}
            disabled={filesDisabled}
            label="Session files"
            description="Use references and results from this chat"
          >
            Session files
          </CanvasMenuAction>
        </>
      ) : (
        <section aria-label="Workflow templates" className="px-2 py-1">
          <p className="mb-3 text-xs leading-5 text-muted-foreground">
            Reuse connected steps and references saved in this browser.
          </p>
          {templates.map((template) => (
            <div key={template.name} className="mb-1 flex items-center gap-1">
              <Button
                variant="ghost"
                size="sm"
                className="min-w-0 flex-1 justify-start truncate"
                onClick={() => {
                  try {
                    const next = appendCanvas(state.document, template.document, true);
                    store.change(next);
                    onSelect(next.items.slice(state.document.items.length).map((item) => item.id));
                    setOpen(false);
                    onFit();
                  } catch (error) {
                    onError(errorMessage(error));
                  }
                }}
              >
                <Sparkles />
                {template.name}
              </Button>
              <Button
                variant="ghost"
                size="icon-sm"
                aria-label={`Delete template ${template.name}`}
                onClick={() => {
                  try {
                    saveTemplates(templates.filter((item) => item.name !== template.name));
                  } catch (error) {
                    onError(errorMessage(error));
                  }
                }}
              >
                <Trash2 />
              </Button>
            </div>
          ))}
          {!templates.length && (
            <p className="mb-4 rounded-lg bg-muted p-3 text-xs text-muted-foreground">
              No saved templates yet. Build a few steps, then save your selection here.
            </p>
          )}
          <form
            className="mt-3 border-t border-border pt-3"
            onSubmit={(event) => {
              event.preventDefault();
              try {
                const document = state.document;
                const ids = canvasSelection(
                  document.items,
                  selected.length ? selected : document.items.map((item) => item.id),
                );
                const template = canvasSchema.parse({
                  ...document,
                  items: document.items
                    .filter((item) => ids.has(item.id))
                    .map((item) =>
                      item.group && !ids.has(item.group) ? { ...item, group: undefined } : item,
                    ),
                  edges: document.edges?.filter(
                    (edge) => ids.has(edge.source) && ids.has(edge.target),
                  ),
                });
                saveTemplates([
                  ...templates.filter((entry) => entry.name !== name.trim()).slice(-19),
                  { name: name.trim(), document: template },
                ]);
                setName("");
              } catch (error) {
                onError(errorMessage(error));
              }
            }}
          >
            <label className="text-xs font-medium" htmlFor={`template-name-${store.sessionId}`}>
              {selected.length ? "Save selection" : "Save this board"}
            </label>
            <div className="mt-2 flex gap-2">
              <input
                id={`template-name-${store.sessionId}`}
                aria-label="Workflow template name"
                value={name}
                onChange={(event) => setName(event.target.value)}
                maxLength={80}
                placeholder="Template name"
                className="h-8 min-w-0 flex-1 rounded-md border border-input bg-background px-2 text-xs"
              />
              <Button
                size="sm"
                disabled={!name.trim() || !state.document.items.length}
                aria-label="Save selection"
              >
                Save
              </Button>
            </div>
          </form>
        </section>
      )}
    </CanvasMenu>
  );
}

export function CanvasSelectionMenu({ store, selected, onSelect, onFit, onError }: StudioProps) {
  const items = store.getSnapshot().document.items;
  const selection = items.filter((item) => selected.includes(item.id));
  const readonly = store.getSnapshot().role === "viewer";
  const frames = new Set(selection.filter((item) => item.kind === "frame").map((item) => item.id));
  function perform(action: () => void) {
    try {
      action();
    } catch (error) {
      onError(errorMessage(error));
    }
  }
  return (
    <CanvasMenu
      label="Selection actions"
      align="end"
      trigger={
        <Button
          variant="ghost"
          size="icon-sm"
          aria-label="More selection actions"
          title="Selection actions"
        >
          <MoreHorizontal />
        </Button>
      }
    >
      <CanvasMenuHeading>{selection.length} selected</CanvasMenuHeading>
      <CanvasMenuAction
        icon={Group}
        disabled={readonly}
        label="Group canvas selection"
        onClick={() =>
          perform(() => {
            onSelect([addItem(store, "frame", selected, true)]);
            onFit();
          })
        }
      >
        Group in frame
      </CanvasMenuAction>
      {(frames.size > 0 || selection.some((item) => item.group)) && (
        <CanvasMenuAction
          icon={Ungroup}
          disabled={readonly}
          label="Ungroup canvas selection"
          onClick={() => {
            store.edit(
              items
                .filter((item) => !frames.has(item.id))
                .map((item) =>
                  item.group && (frames.has(item.group) || selected.includes(item.id))
                    ? { ...item, group: undefined }
                    : item,
                ),
            );
            onSelect(selection.filter((item) => !frames.has(item.id)).map((item) => item.id));
          }}
        >
          Ungroup
        </CanvasMenuAction>
      )}
      <CanvasMenuAction
        icon={selection.every((item) => item.locked) ? Unlock : Lock}
        disabled={readonly}
        label="Toggle canvas selection lock"
        onClick={() => {
          const ids = canvasSelection(items, selected);
          store.edit(
            items.map((item) =>
              ids.has(item.id)
                ? { ...item, locked: !selection.every((item) => item.locked) }
                : item,
            ),
          );
        }}
      >
        {selection.every((item) => item.locked) ? "Unlock" : "Lock"}
      </CanvasMenuAction>
      {selection.filter((item) => item.kind !== "frame").length > 1 && (
        <>
          <CanvasMenuHeading>Align selection</CanvasMenuHeading>
          <div className="grid grid-cols-3 gap-1 px-2 pb-2">
            {["left", "center", "right", "top", "middle", "bottom"].map((direction) => (
              <Button
                key={direction}
                size="sm"
                variant="ghost"
                disabled={readonly}
                onClick={() => {
                  const movable = selection.filter((item) => !item.locked && item.kind !== "frame");
                  const rect = bounds(movable);
                  if (!rect) return;
                  const ids = new Set(movable.map((item) => item.id));
                  store.edit(
                    items.map((item) =>
                      !ids.has(item.id)
                        ? item
                        : {
                            ...item,
                            x:
                              direction === "left"
                                ? rect.x
                                : direction === "center"
                                  ? rect.x + (rect.width - item.width) / 2
                                  : direction === "right"
                                    ? rect.x + rect.width - item.width
                                    : item.x,
                            y:
                              direction === "top"
                                ? rect.y
                                : direction === "middle"
                                  ? rect.y + (rect.height - item.height) / 2
                                  : direction === "bottom"
                                    ? rect.y + rect.height - item.height
                                    : item.y,
                          },
                    ),
                  );
                }}
              >
                {direction}
              </Button>
            ))}
          </div>
        </>
      )}
    </CanvasMenu>
  );
}

export function CanvasBoardMenu({
  store,
  onSelect,
  onFit,
  onError,
  minimap,
  onMinimap,
  onExport,
  exporting,
  allowCollect,
  onArrange,
  extraActions,
}: StudioProps & {
  minimap: boolean;
  onMinimap: () => void;
  onExport: (format: "json" | "png" | "pdf") => void;
  exporting: boolean;
  allowCollect: boolean;
  onArrange: () => void;
  extraActions?: ReactNode;
}) {
  const input = useRef<HTMLInputElement>(null);
  const state = store.getSnapshot();
  const readonly = !state.ready || state.role === "viewer";
  return (
    <>
      <CanvasMenu
        label="Canvas options"
        align="end"
        trigger={
          <Button size="icon-sm" variant="ghost" aria-label="Canvas options" title="Canvas options">
            <MoreHorizontal />
          </Button>
        }
      >
        {extraActions && (
          <fieldset
            aria-label="Workflow and sharing"
            className="flex flex-wrap items-center gap-2 border-b border-border p-2"
          >
            {extraActions}
          </fieldset>
        )}
        <CanvasMenuAction
          icon={Undo2}
          disabled={!state.canUndo}
          label="Undo canvas change"
          onClick={store.undo}
        >
          Undo
        </CanvasMenuAction>
        <CanvasMenuAction
          icon={Redo2}
          disabled={!state.canRedo}
          label="Redo canvas change"
          onClick={store.redo}
        >
          Redo
        </CanvasMenuAction>
        <div className="my-1 border-t border-border" />
        <CanvasMenuHeading>View</CanvasMenuHeading>
        <label className="flex min-h-8 cursor-pointer items-center justify-between gap-3 rounded-md px-3 text-xs hover:bg-accent">
          <span>Snap to grid</span>
          <input
            type="checkbox"
            aria-label="Snap"
            checked={state.document.settings?.snap ?? false}
            disabled={readonly}
            onChange={(event) =>
              store.change({
                ...state.document,
                settings: { ...state.document.settings, snap: event.target.checked },
              })
            }
          />
        </label>
        <label className="flex min-h-8 cursor-pointer items-center justify-between gap-3 rounded-md px-3 text-xs hover:bg-accent">
          <span>Show minimap</span>
          <input type="checkbox" aria-label="Show minimap" checked={minimap} onChange={onMinimap} />
        </label>
        {allowCollect && (
          <label className="flex min-h-8 cursor-pointer items-center justify-between gap-3 rounded-md px-3 text-xs hover:bg-accent">
            <span>Follow new results</span>
            <input
              type="checkbox"
              aria-label="Follow results"
              checked={state.document.settings?.autoCollect ?? false}
              onChange={(event) =>
                store.change({
                  ...state.document,
                  settings: { ...state.document.settings, autoCollect: event.target.checked },
                })
              }
            />
          </label>
        )}
        <CanvasMenuAction
          icon={AlignCenter}
          disabled={readonly || state.document.items.length < 2}
          label="Arrange canvas items"
          onClick={onArrange}
        >
          Tidy layout
        </CanvasMenuAction>
        <div className="my-1 border-t border-border" />
        <CanvasMenuAction
          icon={FileInput}
          disabled={readonly}
          onClick={() => input.current?.click()}
        >
          Import JSON layout
        </CanvasMenuAction>
        <CanvasMenuHeading>Export board</CanvasMenuHeading>
        {(["png", "pdf", "json"] as const).map((format) => (
          <CanvasMenuAction
            key={format}
            icon={format === "png" ? ImageIcon : format === "pdf" ? Layers : FileInput}
            disabled={!state.ready || exporting}
            onClick={() => onExport(format)}
            label={`Export canvas as ${format.toUpperCase()}`}
          >
            {format === "png" ? "PNG image" : format === "pdf" ? "PDF document" : "JSON layout"}
          </CanvasMenuAction>
        ))}
      </CanvasMenu>
      <input
        ref={input}
        type="file"
        accept="application/json,.json"
        aria-label="Import canvas layout"
        className="hidden"
        onChange={async (event) => {
          const file = event.target.files?.[0];
          event.target.value = "";
          if (!file) return;
          try {
            if (file.size > 3 * 1024 * 1024)
              throw new Error("Canvas imports are limited to 3 MiB.");
            const next = appendCanvas(
              state.document,
              canvasSchema.parse(JSON.parse(await file.text())),
            );
            store.change(next);
            onSelect(next.items.slice(state.document.items.length).map((item) => item.id));
            onFit();
          } catch (error) {
            onError(errorMessage(error));
          }
        }}
      />
    </>
  );
}
