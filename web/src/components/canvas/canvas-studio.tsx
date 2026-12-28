import {
  AlignCenter,
  ArrowLeft,
  ChevronDown,
  ChevronRight,
  FileCode2,
  FileInput,
  FolderOpen,
  Group,
  Image as ImageIcon,
  Layers,
  LayoutTemplate,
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
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { MenuAction } from "@/components/ui/menu-action";
import { displayName, msg, useMessages, valueLabel } from "@/i18n";
import { api, errorMessage } from "@/lib/api";
import { getAuthSnapshot } from "@/lib/auth";
import {
  bounds,
  CANVAS_LIMIT,
  type CanvasDocument,
  type CanvasItem,
  canvasObjectCount,
  canvasSchema,
  canvasSelection,
} from "@/lib/canvas";
import type { CanvasExportFormat, CanvasExportOptions } from "@/lib/canvas-export";
import { importCanvasPackage } from "@/lib/canvas-package";
import type { CanvasStore } from "@/lib/canvas-store";
import { appendCanvas } from "@/lib/canvas-template";

import { CanvasCloudTemplates } from "./canvas-library";
import { CanvasMenu, CanvasMenuAction, CanvasMenuHeading } from "./canvas-menu";
import { CanvasSelect } from "./canvas-select";

export { appendCanvas } from "@/lib/canvas-template";

type InsertKind = "note" | "frame" | "text" | "image" | "video" | "audio";
interface StudioProps {
  store: CanvasStore;
  selected: string[];
  onSelect: (ids: string[]) => void;
  onError: (error: string) => void;
}

function addItem(store: CanvasStore, kind: InsertKind, selected: string[] = [], group = false) {
  const items = store.getSnapshot().document.items;
  if (canvasObjectCount(items) >= CANVAS_LIMIT)
    throw new Error(msg("canvas.aCanvasCanContainUpToItems", { 0: CANVAS_LIMIT }));
  const rect = bounds(group ? items.filter((item) => selected.includes(item.id)) : items);
  if (group && rect && (rect.width > 2352 || rect.height > 2328))
    throw new Error(msg("canvas.thisSelectionIsTooLargeForOneFrame"));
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
      ? { ...geometry, kind, title: msg("canvas.untitledFrame") }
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
  onError,
  onCreate,
  onGenerationCreated,
  onUpload,
  onFiles,
  onHtml,
  filesDisabled,
  uploading,
}: StudioProps & {
  onCreate?: () => void;
  onGenerationCreated: (id: string) => void;
  onUpload: () => void;
  onFiles: () => void;
  onHtml: () => void;
  filesDisabled: boolean;
  uploading: boolean;
}) {
  const t = useMessages();

  const state = store.getSnapshot();
  const [open, setOpen] = useState(false);
  const [showTemplates, setShowTemplates] = useState(false);
  const [name, setName] = useState("");
  const keepPromptFocus = useRef(false);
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
      const id = addItem(store, kind);
      if (kind === "note" || kind === "frame") onSelect([id]);
      else {
        keepPromptFocus.current = true;
        onGenerationCreated(id);
      }
    } catch (error) {
      onError(errorMessage(error));
    }
  }
  function saveTemplates(next: typeof templates) {
    localStorage.setItem(key, JSON.stringify(next));
    setTemplates(next);
  }
  return (
    <>
      <div className="flex shrink-0 items-center">
        {onCreate && (
          <Button
            size="toolbar"
            className="rounded-r-none"
            disabled={readonly}
            onClick={onCreate}
            aria-label={t("canvas.startACreation")}
          >
            <Sparkles />
            <span className="hidden @min-[480px]/canvas:inline">{t("canvas.createLabel")}</span>
          </Button>
        )}
        <CanvasMenu
          label={t("canvas.chooseCreationTool")}
          open={open}
          onOpenChange={(next) => {
            if (next) setShowTemplates(false);
            setOpen(next);
          }}
          onCloseAutoFocus={(event) => {
            if (keepPromptFocus.current) event.preventDefault();
            keepPromptFocus.current = false;
          }}
          trigger={
            <Button
              disabled={readonly}
              size={onCreate ? "toolbar-icon" : "toolbar"}
              className={
                onCreate ? "rounded-l-none border-l border-primary-foreground/30" : undefined
              }
              aria-label={t("canvas.chooseCreationTool")}
            >
              {!onCreate && (
                <>
                  <Sparkles />
                  <span className="hidden @min-[480px]/canvas:inline">
                    {t("canvas.createLabel")}
                  </span>
                </>
              )}
              <ChevronDown />
            </Button>
          }
        >
          {!showTemplates ? (
            <>
              {onCreate && (
                <>
                  <CanvasMenuAction
                    icon={Sparkles}
                    onClick={() => {
                      keepPromptFocus.current = true;
                      onCreate();
                    }}
                  >
                    {t("canvas.smartCreation")}
                  </CanvasMenuAction>
                  <div className="my-1 border-t border-border" />
                </>
              )}
              {(
                [
                  ["image", ImageIcon],
                  ["video", Video],
                  ["audio", Music2],
                  ["text", Type],
                ] as const
              ).map(([kind, icon]) => (
                <CanvasMenuAction
                  key={kind}
                  icon={icon}
                  onClick={() => add(kind)}
                  label={t("canvas.addGenerationNode", { 0: valueLabel(kind) })}
                >
                  {t("canvas.generation", { 0: displayName(kind) })}
                </CanvasMenuAction>
              ))}
              <div className="my-1 border-t border-border" />
              <MenuAction onClick={() => setShowTemplates(true)}>
                <LayoutTemplate className="size-3.5 text-muted-foreground" />
                {t("canvas.workflowTemplates")}
                <ChevronRight className="ml-auto size-3.5 text-muted-foreground" />
              </MenuAction>
            </>
          ) : (
            <>
              <MenuAction autoFocus onClick={() => setShowTemplates(false)}>
                <ArrowLeft className="size-3.5" />
                {t("canvas.chooseCreationTool")}
              </MenuAction>
              <section aria-label={t("canvas.workflowTemplates")} className="px-2 py-1">
                {state.serverRuns && (
                  <CanvasCloudTemplates
                    store={store}
                    selected={selected}
                    onSelect={onSelect}
                    onError={onError}
                  />
                )}
                <p className="mb-3 text-xs leading-5 text-muted-foreground">
                  {t("canvas.reuseConnectedStepsAndReferencesSavedInThis")}
                </p>
                {templates.map((template) => (
                  <div key={template.name} className="mb-1 flex items-center gap-1">
                    <Button
                      variant="ghost"
                      size="xs"
                      className="min-w-0 flex-1 justify-start truncate"
                      onClick={() => {
                        try {
                          const next = appendCanvas(state.document, template.document, true);
                          store.change(next);
                          onSelect(
                            next.items.slice(state.document.items.length).map((item) => item.id),
                          );
                          setOpen(false);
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
                      size="icon-xs"
                      aria-label={t("canvas.deleteTemplate", { 0: template.name })}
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
                    {t("canvas.noSavedTemplatesYetBuildAFewSteps")}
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
                            item.group && !ids.has(item.group)
                              ? { ...item, group: undefined }
                              : item,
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
                  <label
                    className="text-xs font-medium"
                    htmlFor={`template-name-${store.sessionId}`}
                  >
                    {selected.length ? t("canvas.saveSelection") : t("canvas.saveThisBoard")}
                  </label>
                  <div className="mt-2 flex gap-2">
                    <Input
                      density="compact"
                      id={`template-name-${store.sessionId}`}
                      aria-label={t("canvas.workflowTemplateName")}
                      value={name}
                      onChange={(event) => setName(event.target.value)}
                      maxLength={80}
                      placeholder={t("common.templateName")}
                      className="flex-1"
                    />
                    <Button
                      size="xs"
                      disabled={!name.trim() || !state.document.items.length}
                      aria-label={t("canvas.saveSelection")}
                    >
                      {t("common.save")}
                    </Button>
                  </div>
                </form>
              </section>
            </>
          )}
        </CanvasMenu>
      </div>
      <CanvasMenu
        label={t("common.addToCanvas")}
        trigger={
          <Button
            size="toolbar"
            variant="secondary"
            disabled={readonly}
            aria-label={t("common.addToCanvas")}
            className="gap-1.5"
          >
            <Plus />
            <span className="hidden @min-[480px]/canvas:inline">{t("common.add")}</span>
            <ChevronDown className="hidden size-3 @min-[480px]/canvas:inline" />
          </Button>
        }
      >
        <CanvasMenuAction
          icon={Upload}
          onClick={onUpload}
          disabled={filesDisabled || uploading}
          label={t("canvas.uploadCanvasFiles")}
        >
          {t("common.uploadFiles")}
        </CanvasMenuAction>
        <CanvasMenuAction
          icon={FolderOpen}
          onClick={onFiles}
          disabled={filesDisabled}
          label={t("common.sessionFiles")}
          description={t("canvas.useReferencesAndResultsFromThisChat")}
        >
          {t("common.sessionFiles")}
        </CanvasMenuAction>
        <div className="my-1 border-t border-border" />
        <CanvasMenuAction
          icon={FileCode2}
          label={t("canvas.htmlCard")}
          onClick={onHtml}
          disabled={filesDisabled || uploading}
          description={t("canvas.htmlCardHint")}
        >
          {t("canvas.htmlCard")}
        </CanvasMenuAction>
        <CanvasMenuAction icon={StickyNote} onClick={() => add("note")} label={t("common.addNote")}>
          {t("common.note")}
        </CanvasMenuAction>
        <CanvasMenuAction icon={Layers} onClick={() => add("frame")} label={t("common.addFrame")}>
          {t("common.frame")}
        </CanvasMenuAction>
      </CanvasMenu>
    </>
  );
}

export function CanvasSelectionMenu({ store, selected, onSelect, onError }: StudioProps) {
  const t = useMessages();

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
      label={t("canvas.selectionActions")}
      align="end"
      trigger={
        <Button
          variant="ghost"
          size="icon-xs"
          aria-label={t("canvas.moreSelectionActions")}
          title={t("canvas.selectionActions")}
        >
          <MoreHorizontal />
        </Button>
      }
    >
      <CanvasMenuHeading>{t("canvas.selectionActions")}</CanvasMenuHeading>
      <CanvasMenuAction
        icon={Group}
        disabled={readonly}
        label={t("canvas.groupCanvasSelection")}
        onClick={() =>
          perform(() => {
            onSelect([addItem(store, "frame", selected, true)]);
          })
        }
      >
        {t("canvas.groupInFrame")}
      </CanvasMenuAction>
      {(frames.size > 0 || selection.some((item) => item.group)) && (
        <CanvasMenuAction
          icon={Ungroup}
          disabled={readonly}
          label={t("canvas.ungroupCanvasSelection")}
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
          {t("common.ungroup")}
        </CanvasMenuAction>
      )}
      <CanvasMenuAction
        icon={selection.every((item) => item.locked) ? Unlock : Lock}
        disabled={readonly}
        label={t("canvas.toggleCanvasSelectionLock")}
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
        {selection.every((item) => item.locked) ? t("common.unlock") : t("common.lock")}
      </CanvasMenuAction>
      {selection.filter((item) => item.kind !== "frame").length > 1 && (
        <>
          <CanvasMenuHeading>{t("canvas.alignSelection")}</CanvasMenuHeading>
          <div className="grid grid-cols-3 gap-1 px-2 pb-2">
            {["left", "center", "right", "top", "middle", "bottom"].map((direction) => (
              <Button
                key={direction}
                size="xs"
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
                {valueLabel(direction)}
              </Button>
            ))}
          </div>
        </>
      )}
      <CanvasMenuAction
        icon={Trash2}
        label={t("canvas.removeSelectedItemsFromCanvas")}
        disabled={readonly}
        description={t("canvas.originalFilesStayInSessionFiles")}
        onClick={() => {
          const ids = canvasSelection(items, selected);
          store.edit(items.filter((item) => !ids.has(item.id) || item.locked));
          onSelect([]);
        }}
      >
        {t("canvas.removeFromCanvas")}
      </CanvasMenuAction>
    </CanvasMenu>
  );
}

export function CanvasBoardMenu({
  store,
  selected,
  onSelect,
  onError,
  minimap,
  onMinimap,
  onExport,
  exporting,
  allowCollect,
  onArrange,
  arranging,
  extraActions,
}: StudioProps & {
  minimap: boolean;
  onMinimap: () => void;
  onExport: (format: CanvasExportFormat, options: CanvasExportOptions) => void;
  exporting: boolean;
  allowCollect: boolean;
  onArrange: (scope: "board" | "selection") => void;
  arranging: boolean;
  extraActions?: ReactNode;
}) {
  const t = useMessages();

  const input = useRef<HTMLInputElement>(null);
  const [exportScope, setExportScope] = useState<"board" | "selection" | "frames">("board");
  const [exportScale, setExportScale] = useState(2);
  const [importing, setImporting] = useState(false);
  const state = store.getSnapshot();
  const readonly = !state.ready || state.role === "viewer";
  return (
    <>
      <CanvasMenu
        label={t("canvas.canvasOptions")}
        align="end"
        trigger={
          <Button
            size="toolbar-icon"
            variant="ghost"
            aria-label={t("canvas.canvasOptions")}
            title={t("canvas.canvasOptions")}
          >
            <MoreHorizontal />
          </Button>
        }
      >
        {extraActions && (
          <fieldset
            aria-label={t("canvas.workflowAndSharing")}
            className="flex flex-wrap items-center gap-2 border-b border-border p-2"
          >
            {extraActions}
          </fieldset>
        )}
        <CanvasMenuAction
          icon={Undo2}
          disabled={!state.canUndo}
          label={t("canvas.undoCanvasChange")}
          onClick={store.undo}
        >
          {t("common.undo")}
        </CanvasMenuAction>
        <CanvasMenuAction
          icon={Redo2}
          disabled={!state.canRedo}
          label={t("canvas.redoCanvasChange")}
          onClick={store.redo}
        >
          {t("common.redo")}
        </CanvasMenuAction>
        <div className="my-1 border-t border-border" />
        <CanvasMenuHeading>{t("common.view")}</CanvasMenuHeading>
        <label className="flex min-h-8 cursor-pointer items-center justify-between gap-3 rounded-md px-3 text-xs hover:bg-accent">
          <span>{t("common.snapToGrid")}</span>
          <Input
            density="compact"
            type="checkbox"
            aria-label={t("common.snap")}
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
          <span>{t("common.showMinimap")}</span>
          <Input
            density="compact"
            type="checkbox"
            aria-label={t("common.showMinimap")}
            checked={minimap}
            onChange={onMinimap}
          />
        </label>
        {allowCollect && (
          <label className="flex min-h-8 cursor-pointer items-center justify-between gap-3 rounded-md px-3 text-xs hover:bg-accent">
            <span>{t("canvas.followNewResults")}</span>
            <Input
              density="compact"
              type="checkbox"
              aria-label={t("canvas.followResults")}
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
          disabled={readonly || arranging || state.document.items.length < 2}
          label={t("canvas.arrangeCanvasItems")}
          onClick={() => onArrange("board")}
        >
          {arranging ? t("common.tidying") : t("common.tidyLayout")}
        </CanvasMenuAction>
        {selected.length > 0 && (
          <CanvasMenuAction
            icon={AlignCenter}
            disabled={readonly || arranging}
            onClick={() => onArrange("selection")}
          >
            {t("canvas.tidySelection")}
          </CanvasMenuAction>
        )}
        <div className="my-1 border-t border-border" />
        <CanvasMenuAction
          icon={FileInput}
          disabled={readonly || importing || state.role !== "owner"}
          onClick={() => input.current?.click()}
        >
          {importing ? t("canvas.importingMedia") : t("canvas.importLayoutOrMediaPackage")}
        </CanvasMenuAction>
        <CanvasMenuHeading>{t("common.exportBoard")}</CanvasMenuHeading>
        <label className="flex items-center justify-between gap-2 px-3 py-1 text-xs">
          {t("common.area")}
          <CanvasSelect
            aria-label={t("common.exportArea")}
            value={exportScope}
            className="w-40"
            onValueChange={(value) => setExportScope(value as typeof exportScope)}
            options={[
              { value: "board", label: t("common.wholeBoard") },
              { value: "selection", label: t("common.selection"), disabled: !selected.length },
              { value: "frames", label: t("canvas.pdfPagePerFrame") },
            ]}
          />
        </label>
        <label className="flex items-center justify-between gap-2 px-3 py-1 text-xs">
          {t("common.resolution")}
          <CanvasSelect
            aria-label={t("canvas.exportResolution")}
            value={exportScale}
            className="w-20"
            onValueChange={(value) => setExportScale(Number(value))}
            options={[
              { value: "1", label: "1×" },
              { value: "2", label: "2×" },
              { value: "4", label: "4×" },
            ]}
          />
        </label>
        <p className="px-3 py-1 text-caption text-muted-foreground">
          {t("canvas.rasterExportsFitWithin8192Px32Megapixels")}
        </p>
        {(["png", "svg", "pdf", "json", "zip"] as const).map((format) => (
          <CanvasMenuAction
            key={format}
            icon={format === "png" ? ImageIcon : format === "pdf" ? Layers : FileInput}
            disabled={
              !state.ready ||
              exporting ||
              (exportScope === "frames" && (format === "png" || format === "svg"))
            }
            onClick={() => onExport(format, { scope: exportScope, scale: exportScale })}
            label={t("canvas.exportCanvasAs", { 0: format.toUpperCase() })}
          >
            {format === "png"
              ? t("common.pngImage")
              : format === "svg"
                ? t("common.svgImage")
                : format === "pdf"
                  ? t("common.pdfDocument")
                  : format === "zip"
                    ? t("canvas.zipWithMedia")
                    : t("common.jsonLayout")}
          </CanvasMenuAction>
        ))}
      </CanvasMenu>
      <Input
        ref={input}
        type="file"
        accept="application/json,.json,application/zip,.zip"
        aria-label={t("canvas.importCanvasLayout")}
        className="hidden"
        onChange={async (event) => {
          const file = event.target.files?.[0];
          event.target.value = "";
          if (!file) return;
          setImporting(true);
          try {
            if (!file.name.toLowerCase().endsWith(".zip") && file.size > 8 * 1024 * 1024)
              throw new Error(t("canvas.canvasJSONImportsAreLimitedTo8MiB"));
            const next = appendCanvas(
              state.document,
              file.name.toLowerCase().endsWith(".zip")
                ? await importCanvasPackage(file, (media) => api.uploadFile(store.sessionId, media))
                : canvasSchema.parse(JSON.parse(await file.text())),
            );
            store.change(next);
            onSelect(next.items.slice(state.document.items.length).map((item) => item.id));
          } catch (error) {
            onError(errorMessage(error));
          } finally {
            setImporting(false);
          }
        }}
      />
    </>
  );
}
