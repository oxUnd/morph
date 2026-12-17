import { ArrowUp, Maximize2, Minimize2, RotateCcw, SlidersHorizontal, Square } from "lucide-react";
import { useEffect, useLayoutEffect, useRef, useState } from "react";
import { FileThumbnail } from "@/components/files/file-thumbnail";
import { Button } from "@/components/ui/button";
import { CloseButton } from "@/components/ui/close-button";
import { useMessages, valueLabel } from "@/i18n";
import { type CanvasItem, canvasOutputType, type Rect, type Viewport } from "@/lib/canvas";
import {
  type CanvasGeneration,
  canvasReferenceLabel,
  currentVersion,
  versionFile,
} from "@/lib/canvas-creative";
import type { CanvasStore } from "@/lib/canvas-store";
import { availableTasks, taskAction, tasks, videoTaskSource } from "@/lib/canvas-tasks";
import { blockedCanvasSteps } from "@/lib/canvas-workflow";
import { cn } from "@/lib/utils";
import { DepthSettings } from "./canvas-depth";
import { FollowFields } from "./canvas-follow";
import { useGeneration } from "./canvas-generation";
import { CanvasInputMenu, itemIcon } from "./canvas-input-menu";
import { CanvasMenu } from "./canvas-menu";
import { outputIcons, promptHints } from "./canvas-prompt";
import { CanvasPromptInput } from "./canvas-prompt-input";
import { type ModelCatalog, selectedModel, stepUsage } from "./canvas-reference-limits";
import { CanvasCreativeSettings, outputSizeLabel, resultSettings } from "./canvas-settings";
import { taskIcons } from "./canvas-task-actions";
import { TaskControls } from "./canvas-task-controls";

export function hasGenerationSheet(item: CanvasItem): item is CanvasGeneration {
  return item.kind === "generation" && !item.locked;
}

// Only the anchor is in world coordinates. The editor always uses screen pixels.
export function generationSheetPosition(
  card: Rect,
  view: Viewport,
  pane: Pick<Rect, "width" | "height">,
  large: boolean,
  references: boolean,
  processing = false,
  videoTiming = false,
) {
  const inset = pane.width < 480 ? 8 : 16;
  const width = Math.min(
    large ? 1120 : videoTiming ? 592 : processing ? 540 : 960,
    Math.max(0, pane.width - 2 * inset),
  );
  const center = view.x + (card.x + card.width / 2) * view.zoom;
  const left = Math.max(inset, Math.min(center - width / 2, pane.width - width - inset));
  const footer = pane.height < 320 ? inset : 56;
  const available = Math.max(0, pane.height - footer - inset);
  const height = Math.min(
    videoTiming ? (large ? 800 : 552) : large ? 540 : processing ? 316 : references ? 250 : 212,
    available,
  );
  // When the selection toolbar flips below the card, leave room for it.
  const cardTop = view.y + card.y * view.zoom;
  const below = view.y + (card.y + card.height) * view.zoom + (cardTop < 56 ? 58 : 14);
  const above = cardTop - height - 56;
  const lowest = pane.height - footer - height;
  // Shrink the preview before covering the selection toolbar, while keeping
  // enough room for the video, timeline and primary action together.
  if (videoTiming && !large && below > lowest && above < inset) {
    const afterToolbar = cardTop < 56 ? below : cardTop;
    const roomBelow = pane.height - footer - afterToolbar;
    const roomAbove = cardTop - 56 - inset;
    if (roomBelow >= 430 && afterToolbar > lowest)
      return { width, left, top: afterToolbar, height: roomBelow };
    if (roomAbove >= 430 && afterToolbar > lowest)
      return { width, left, top: inset, height: roomAbove };
  }
  const top = large
    ? inset + (available - height) / 2
    : below <= lowest
      ? below
      : above >= inset
        ? above
        : lowest;
  return { width, height, left, top: Math.max(inset, Math.min(top, lowest)) };
}

export function CanvasGenerationSheet({
  store,
  node,
  view,
  pane,
  catalog,
  onReference,
  onClose,
}: {
  store: CanvasStore;
  node: CanvasGeneration;
  view: Viewport;
  pane: Pick<Rect, "width" | "height">;
  catalog?: ModelCatalog;
  onReference: (id: string) => void;
  onClose: () => void;
}) {
  const t = useMessages();
  const [large, setLarge] = useState(false);
  const sheet = useRef<HTMLElement>(null);
  const prompt = useRef<HTMLTextAreaElement>(null);
  const {
    runner,
    progress,
    document,
    readonly,
    canRun,
    task,
    local,
    inputs,
    follow,
    current,
    file,
    running,
    branchStop,
    stopLabel,
  } = useGeneration(store, node);
  const agent = task === "agent";
  const depth = node.settings?.operation === "depth";
  const creative = !task && !depth;
  const processing = local || depth;
  const videoTiming = canRun && !!videoTaskSource(document, task, inputs);
  const [timingBlocked, setTimingBlocked] = useState(false);
  const model = creative ? selectedModel(catalog, node.modality, node.settings) : undefined;
  const config = creative ? resultSettings(model, node.modality, node.settings, follow) : undefined;
  const usage = stepUsage(catalog, document, node);
  const unavailable =
    creative && (node.settings?.model !== undefined || (catalog && !model?.configured));
  const warning =
    usage?.error ||
    follow?.error ||
    (unavailable && t("canvas.theSavedModelIsNoLongerAConfigured"));
  const invalid = !!(
    timingBlocked ||
    warning ||
    follow?.pending ||
    config?.invalidSize ||
    config?.invalidRatio ||
    config?.invalidDuration ||
    (task && !availableTasks(inputs).includes(task)) ||
    (depth && (inputs.length !== 1 || canvasOutputType(inputs[0]) !== "video"))
  );
  const disabled = !canRun || readonly || progress.running || !node.prompt.trim() || invalid;
  const label = depth
    ? t("common.extractDepth")
    : task
      ? taskAction(task, !!current, videoTiming)
      : t("canvas.generate", { 0: valueLabel(node.modality) });
  const Icon = task ? taskIcons[task] : outputIcons[node.modality];
  const name =
    node.title ||
    (task
      ? tasks[task].title
      : depth
        ? t("common.videoDepth")
        : t("canvas.generation", { 0: valueLabel(node.modality) }));
  const format = outputSizeLabel(
    follow?.resolved.size || node.settings?.size || model?.controls?.default_size || "",
  );
  const sizeLabel = [
    format,
    node.settings?.count && node.settings.count > 1 ? `×${node.settings.count}` : "",
  ]
    .filter(Boolean)
    .join(" ");
  const modelLabel = model?.key || model?.model || t("canvas.configuredDefault");
  const position = generationSheetPosition(
    node,
    view,
    pane,
    large,
    !!inputs.length,
    processing,
    videoTiming,
  );
  const beforeResize = useRef<typeof position | null>(null);
  function resize(expand: boolean) {
    beforeResize.current = position;
    setLarge(expand);
  }
  useLayoutEffect(() => {
    const from = beforeResize.current;
    beforeResize.current = null;
    if (!from || !sheet.current?.animate || matchMedia("(prefers-reduced-motion: reduce)").matches)
      return;
    sheet.current.animate(
      [from, position].map(({ left, top, width, height }) => ({
        left: `${left}px`,
        top: `${top}px`,
        width: `${width}px`,
        height: `${height}px`,
      })),
      { duration: 280, easing: "cubic-bezier(0.2, 0.85, 0.25, 1)" },
    );
  });
  useEffect(() => {
    (prompt.current ?? sheet.current)?.focus({ preventScroll: true });
  }, []);
  function change(settings: NonNullable<CanvasGeneration["settings"]>) {
    store.edit(
      document.items.map((item) =>
        item.id === node.id && item.kind === "generation" ? { ...item, settings } : item,
      ),
    );
  }
  function removeInput(id: string) {
    store.change({
      ...document,
      edges: document.edges?.filter((edge) => edge.target !== node.id || edge.source !== id),
    });
  }
  function generate(revise = false) {
    if (disabled) return;
    void runner.run(
      [node.id],
      revise && current ? { nodeId: node.id, versionId: current.id } : undefined,
    );
    onClose();
  }
  return (
    <section
      ref={sheet}
      role="dialog"
      tabIndex={-1}
      aria-label={name}
      data-canvas-control
      data-generation-sheet
      data-expanded={large}
      style={pane.width && pane.height ? position : undefined}
      className="canvas-generation-sheet @container/sheet absolute z-30 flex min-w-0 flex-col overflow-y-auto overscroll-contain rounded-[22px] border border-border/80 bg-card p-3 text-card-foreground shadow-[0_5px_12px_rgb(0_0_0/0.05),0_18px_52px_rgb(0_0_0/0.14)] dark:bg-[#292929] dark:border-white/10 dark:shadow-[0_14px_48px_rgb(0_0_0/0.32)] @min-[600px]/canvas:p-4"
      onKeyDown={(event) => {
        if (
          event.nativeEvent.isComposing ||
          event.defaultPrevented ||
          !event.currentTarget.contains(event.target as Node)
        )
          return;
        if (event.key === "Escape") {
          event.stopPropagation();
          event.preventDefault();
          if (large) resize(false);
          else onClose();
        } else if (
          event.key === "Enter" &&
          (event.metaKey || event.ctrlKey) &&
          event.target === prompt.current
        ) {
          event.preventDefault();
          generate();
        }
      }}
    >
      <header className="flex min-h-0 shrink-0 items-start justify-between gap-2">
        {!local && inputs.length ? (
          <fieldset
            aria-label={t("canvas.creationReferences")}
            className="flex min-w-0 items-center gap-2 overflow-x-auto overscroll-contain p-1"
          >
            {inputs.map((source) => {
              const label = canvasReferenceLabel(source);
              const asset =
                source.kind === "file"
                  ? source
                  : source.kind === "generation"
                    ? versionFile(document, currentVersion(document, source))
                    : undefined;
              const SourceIcon = itemIcon(source);
              return (
                <div key={source.id} className="group/ref relative shrink-0">
                  <button
                    type="button"
                    title={label}
                    aria-label={t("canvas.goToCard", { 0: label })}
                    className="grid size-12 place-items-center overflow-hidden rounded-xl bg-muted text-muted-foreground hover:ring-2 hover:ring-ring"
                    onClick={() => onReference(source.id)}
                  >
                    {asset && canRun ? (
                      <FileThumbnail
                        sessionId={store.sessionId}
                        file={asset.file}
                        className="size-full rounded-none"
                      />
                    ) : (
                      <SourceIcon className="size-5" />
                    )}
                  </button>
                  {!readonly && (
                    <CloseButton
                      size="icon-xs"
                      aria-label={t("canvas.removeReference", { 0: label })}
                      className="absolute -right-1 -top-1 size-5 rounded-full border bg-card shadow-sm [@media(hover:hover)]:opacity-0 group-hover/ref:opacity-100 group-focus-within/ref:opacity-100"
                      onClick={() => removeInput(source.id)}
                    />
                  )}
                </div>
              );
            })}
          </fieldset>
        ) : (
          <span className="flex h-8 min-w-0 items-center gap-2 px-1 text-sm font-medium text-muted-foreground">
            <Icon className="size-4 shrink-0" />
            <span className="truncate">{name}</span>
          </span>
        )}
        <div className="flex shrink-0 gap-0.5 text-muted-foreground">
          <Button
            type="button"
            variant="ghost"
            size="icon-sm"
            className="rounded-full"
            aria-label={large ? t("common.collapse") : t("common.expand")}
            title={large ? t("common.collapse") : t("common.expand")}
            aria-expanded={large}
            onClick={() => resize(!large)}
          >
            {large ? <Minimize2 /> : <Maximize2 />}
          </Button>
          <CloseButton
            aria-label={t("canvas.closeCreationForm")}
            className="rounded-full"
            onClick={onClose}
          />
        </div>
      </header>
      {task && local ? (
        <div className="my-3 flex flex-1 flex-col">
          <TaskControls
            onTimingBlocked={setTimingBlocked}
            task={task}
            node={node}
            store={store}
            disabled={!!readonly}
            onReference={onReference}
            onRemove={readonly ? undefined : removeInput}
          />
        </div>
      ) : depth ? (
        <fieldset className="my-3 flex-1 space-y-2" disabled={readonly}>
          <legend className="text-xs text-muted-foreground">
            {t("canvas.localVidDepthRequiresOneVideo")}
          </legend>
          <DepthSettings settings={node.settings ?? {}} change={change} />
        </fieldset>
      ) : (
        <CanvasPromptInput
          inputRef={prompt}
          aria-label={agent ? t("canvas.agentTaskInstructions") : t("canvas.generationNodePrompt")}
          store={store}
          source={{ node, blocked: blockedCanvasSteps(progress) }}
          usage={usage}
          disabled={readonly}
          maxLength={20000}
          variant="embedded"
          placeholder={
            agent
              ? t("canvas.whatShouldTheAgentDoWithTheseInputs")
              : current
                ? t("canvas.describeTheNextChange")
                : promptHints[node.modality]
          }
          className="my-2 min-h-6 flex-1 overflow-y-auto overscroll-contain px-1 py-1 text-reading leading-7 focus-visible:outline-none"
        />
      )}
      {warning && (
        <p role="alert" className="max-h-10 shrink-0 overflow-y-auto text-xs text-destructive">
          {warning}
        </p>
      )}
      <div className="flex shrink-0 items-center gap-1">
        <div className="flex min-w-0 flex-1 items-center gap-1 overflow-x-auto overscroll-contain">
          <CanvasInputMenu compact store={store} node={node} disabled={!!readonly} usage={usage} />
          {creative && follow?.fields.length && !follow.error ? (
            <div className="hidden @min-[400px]/sheet:block shrink-0 [&_button]:border-transparent [&_button]:bg-transparent [&_button]:shadow-none [&_button:hover]:bg-accent">
              <FollowFields
                store={store}
                nodeId={node.id}
                follow={follow}
                disabled={readonly}
                change={change}
              />
            </div>
          ) : null}
          {agent ? (
            <TaskControls
              task={task}
              node={node}
              store={store}
              disabled={!!readonly}
              hideInputs
              compactHint
              onReference={onReference}
            />
          ) : creative ? (
            <CanvasMenu
              label={t("canvas.generationSettings")}
              trigger={
                <Button
                  type="button"
                  variant="ghost"
                  size="sm"
                  aria-label={t("canvas.generationSettings")}
                  title={t("canvas.generationSettings")}
                  className={cn(
                    "min-w-8 max-w-full rounded-full px-2",
                    invalid && "text-destructive",
                  )}
                >
                  <SlidersHorizontal />
                  {sizeLabel && (
                    <span className="hidden @min-[520px]/sheet:inline">{sizeLabel}</span>
                  )}
                  <span className="hidden max-w-60 truncate @min-[320px]/sheet:block">
                    {modelLabel}
                  </span>
                </Button>
              }
            >
              <div className="p-3">
                <CanvasCreativeSettings
                  sessionId={store.sessionId}
                  modality={node.modality}
                  settings={node.settings}
                  disabled={readonly}
                  server={store.getSnapshot().serverRuns && canRun}
                  follow={follow}
                  onChange={change}
                  inspectorFields={
                    <FollowFields
                      labeled
                      store={store}
                      nodeId={node.id}
                      follow={follow}
                      disabled={readonly}
                      change={change}
                    />
                  }
                />
              </div>
            </CanvasMenu>
          ) : null}
        </div>
        {creative && current && !running && (
          <Button
            type="button"
            size="sm"
            variant="ghost"
            aria-label={t("common.revise")}
            title={t("common.revise")}
            className="rounded-full px-2"
            disabled={disabled || (!!current.file_id && !file)}
            onClick={() => generate(true)}
          >
            <RotateCcw />
            <span className="hidden @min-[540px]/sheet:inline">{t("common.revise")}</span>
          </Button>
        )}
        {running ? (
          <Button
            type="button"
            size="icon"
            className="rounded-full"
            aria-label={stopLabel}
            title={stopLabel}
            onClick={() => void runner.cancel(branchStop ? node.id : undefined)}
          >
            <Square />
          </Button>
        ) : (
          <Button
            type="button"
            size={processing ? "sm" : "icon"}
            className="rounded-full [&_svg]:size-5 disabled:bg-muted disabled:text-muted-foreground"
            aria-label={label}
            title={current && creative ? t("canvas.generateAgain") : label}
            disabled={disabled}
            onClick={() => generate()}
          >
            {processing && label}
            <ArrowUp />
          </Button>
        )}
      </div>
    </section>
  );
}
