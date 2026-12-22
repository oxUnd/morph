import * as Popover from "@radix-ui/react-popover";
import {
  ArrowUp,
  ArrowUpRight,
  ChevronDown,
  Copy,
  Flag,
  Loader2,
  MessageCirclePlus,
  SlidersHorizontal,
} from "lucide-react";
import { type RefObject, useId, useState } from "react";
import { Markdown } from "@/components/markdown";
import { Button } from "@/components/ui/button";
import { CloseButton } from "@/components/ui/close-button";
import { PopoverContent } from "@/components/ui/popover";
import { useSessionStreams } from "@/hooks/use-session-stream";
import { displayName, msg, useMessages, valueLabel } from "@/i18n";
import { errorMessage } from "@/lib/api";
import type { CanvasItem } from "@/lib/canvas";
import {
  type CanvasGeneration,
  creativeStep,
  generationVersions,
  versionFile,
} from "@/lib/canvas-creative";
import type { CanvasStore } from "@/lib/canvas-store";
import { useFileManager } from "@/lib/file-context";
import { canvasInputResources } from "@/lib/input-resources";
import { CanvasCreationReferences } from "./canvas-creation-references";
import { FollowFields, remapFollow, useCanvasFollow } from "./canvas-follow";
import { CanvasMenu, CanvasMenuAction } from "./canvas-menu";
import { outputIcons, promptHints } from "./canvas-prompt";
import { type CanvasPromptDraft, CanvasPromptInput } from "./canvas-prompt-input";
import { type ModelCatalog, referenceUsage, selectedModel } from "./canvas-reference-limits";
import { CanvasSelect } from "./canvas-select";
import { CanvasCreativeSettings, outputSizeLabel } from "./canvas-settings";

function settingsSummary(
  model: ModelCatalog["image"][number] | undefined,
  settings: CanvasGeneration["settings"],
) {
  const controls = model?.controls;
  const size = settings?.size || controls?.default_size;
  const duration = settings?.duration || controls?.default_duration;
  return [
    size && outputSizeLabel(size),
    duration ? `${controls?.duration_mode === "target" ? "≈" : ""}${duration}s` : "",
    settings?.count && settings.count > 1 ? msg("common.results", { 0: settings.count }) : "",
    model?.key,
  ]
    .filter(Boolean)
    .join(" · ");
}

interface CreationProps {
  inputRef: RefObject<HTMLTextAreaElement | null>;
  type?: CanvasGeneration["modality"];
  onConfigure: (type: CanvasGeneration["modality"]) => void;
  store: CanvasStore;
  references: string[];
  onReferencesChange: (ids: string[]) => void;
  onStart: () => void;
  onUpload: () => void;
  onFiles: () => void;
  uploading: boolean;
  catalog?: ModelCatalog;
  onSubmitted: (turnId: string) => void;
  onCreated: (id: string) => void;
  onClose: () => void;
}

export function CanvasCreation(props: CreationProps) {
  const [direction, setDirection] = useState("");
  const draft: CanvasPromptDraft = {
    value: direction,
    references: props.references,
    onReferencesChange: props.onReferencesChange,
    onText(value) {
      props.onStart();
      setDirection(value);
    },
  };
  return props.type ? (
    <TypedCreation key={props.type} {...props} draft={draft} type={props.type} />
  ) : (
    <IntentCreation {...props} draft={draft} />
  );
}

type DraftProps = CreationProps & { draft: CanvasPromptDraft };

function IntentCreation({
  onConfigure,
  store,
  references,
  inputRef,
  draft,
  onSubmitted,
  onClose,
  onReferencesChange,
  onStart,
  onUpload,
  onFiles,
  uploading,
}: DraftProps) {
  const t = useMessages();
  const stream = useSessionStreams().get(store.sessionId);
  const [pending, setPending] = useState(false);
  const [error, setError] = useState("");
  const { document } = store.getSnapshot();
  const inputs = document.items.filter((item) => references.includes(item.id));
  const disabled = pending || uploading || !draft.value.trim();
  async function submit() {
    if (disabled) return;
    setPending(true);
    setError("");
    try {
      if (inputs.length !== new Set(references).size)
        throw new Error(t("canvas.thisReferencedCardIsNoLongerAvailable"));
      const turnId = await stream.submitCanvasIntent(
        draft.value.trim(),
        canvasInputResources(document, store.sessionId, inputs),
      );
      onSubmitted(turnId);
      onClose();
    } catch (failure) {
      setError(errorMessage(failure));
    } finally {
      setPending(false);
    }
  }
  return (
    <form
      aria-label={t("canvas.createWithMorph")}
      data-canvas-control
      className="absolute inset-x-3 bottom-16 z-20 mx-auto grid max-h-[calc(100%-6rem)] max-w-xl grid-cols-[auto_minmax(0,1fr)_auto_auto_auto] items-end gap-x-1 overflow-y-auto overscroll-contain rounded-[1.75rem] border border-border bg-card p-2 shadow-[0_3px_8px_rgb(0_0_0/0.04),0_12px_34px_rgb(0_0_0/0.09)] transition-colors has-[textarea:focus]:border-ring @min-[420px]/canvas:gap-x-2"
      onSubmit={(e) => {
        e.preventDefault();
        void submit();
      }}
    >
      <CanvasCreationReferences
        inline
        document={document}
        inputs={inputs}
        usage={undefined}
        uploading={uploading}
        onChange={(ids) => {
          onStart();
          onReferencesChange(ids);
        }}
        onUpload={() => {
          onStart();
          onUpload();
        }}
        onFiles={() => {
          onStart();
          onFiles();
        }}
      />
      <CanvasPromptInput
        variant="embedded"
        rows={1}
        inputRef={inputRef}
        data-creation-prompt
        aria-label={t("canvas.creativeDirection")}
        store={store}
        source={draft}
        maxLength={20000}
        disabled={pending}
        placeholder={t("canvas.intentPlaceholder")}
        className="field-sizing-content max-h-44 min-h-9 flex-1 overflow-y-auto px-1 py-1.5 text-reading leading-6 focus-visible:outline-none"
        onKeyDown={(e) => {
          if (!e.nativeEvent.isComposing && e.key === "Enter" && !e.shiftKey) {
            e.preventDefault();
            void submit();
          }
        }}
      />
      <CanvasMenu
        label={t("canvas.generationSettings")}
        onCloseAutoFocus={(event) => {
          if (window.document.activeElement?.hasAttribute("data-creation-prompt"))
            event.preventDefault();
        }}
        trigger={
          <Button
            type="button"
            disabled={pending}
            size="icon-sm"
            variant="ghost"
            className="my-0.5 rounded-full text-muted-foreground"
            aria-label={t("canvas.generationSettings")}
            title={t("canvas.generationSettings")}
          >
            <SlidersHorizontal />
          </Button>
        }
      >
        {(["image", "video", "audio", "text"] as const).map((type) => (
          <CanvasMenuAction key={type} icon={outputIcons[type]} onClick={() => onConfigure(type)}>
            {t("canvas.generate", { 0: valueLabel(type) })}
          </CanvasMenuAction>
        ))}
      </CanvasMenu>
      <CloseButton
        size="icon-sm"
        className="my-0.5 rounded-full text-muted-foreground"
        disabled={pending}
        aria-label={t("canvas.closeCreationForm")}
        onClick={onClose}
      />
      <Button
        type="submit"
        size="icon"
        disabled={disabled}
        aria-label={t("common.send")}
        title={t("common.send")}
        aria-keyshortcuts="Enter"
        className="rounded-full disabled:bg-accent disabled:text-primary [&_svg]:size-5"
      >
        {pending ? <Loader2 className="animate-spin" /> : <ArrowUp />}
      </Button>
      {error && (
        <p role="alert" className="col-span-full px-3 py-1 text-xs text-destructive">
          {error}
        </p>
      )}
    </form>
  );
}

function TypedCreation({
  inputRef,
  type,
  draft,
  catalog,
  store,
  references,
  onReferencesChange,
  onStart,
  onUpload,
  onFiles,
  uploading,
  onCreated,
  onClose,
}: DraftProps & { type: CanvasGeneration["modality"] }) {
  const t = useMessages();

  const [modality, setModality] = useState(type);
  const [error, setError] = useState("");
  const [settings, setSettings] = useState<CanvasGeneration["settings"]>();
  const [settingsOpen, setSettingsOpen] = useState(false);
  const settingsId = useId();
  const { document, serverRuns } = store.getSnapshot();
  const inputs = document.items.filter(
    (item) => references.includes(item.id) && item.kind !== "frame",
  );
  const model = selectedModel(catalog, modality, settings);
  const usage = referenceUsage(model?.controls, inputs);
  const follow = useCanvasFollow(store, modality, settings, inputs, undefined, catalog);
  const summary = settingsSummary(model, follow?.resolved ?? settings);
  const canCreate =
    !!draft.value.trim() && !usage?.error && !uploading && !follow?.pending && !follow?.error;
  const OutputIcon = outputIcons[modality];
  function create() {
    if (!canCreate) return;
    try {
      const next = creativeStep(
        store.getSnapshot().document,
        references,
        modality,
        draft.value.trim(),
      );
      store.change({
        ...next.document,
        items: next.document.items.map((item) =>
          item.id === next.id ? { ...item, settings } : item,
        ),
      });
      if (store.getSnapshot().error) throw new Error(store.getSnapshot().error as string);
      onCreated(next.id);
    } catch (failure) {
      setError(errorMessage(failure));
    }
  }
  return (
    <form
      aria-label={t("canvas.createWithMorph")}
      data-canvas-control
      className="@container/create absolute inset-x-3 bottom-16 z-20 mx-auto grid max-h-[calc(100%-6rem)] max-w-xl grid-cols-1 gap-2.5 overflow-y-auto overscroll-contain rounded-xl bg-card p-3 shadow-xl ring-1 ring-border focus-within:ring-primary/50 @min-[480px]/canvas:p-4"
      onSubmit={(event) => {
        event.preventDefault();
        create();
      }}
    >
      <div className="flex items-center gap-2">
        <OutputIcon className="size-4 text-primary" />
        <h3
          className="text-sm font-semibold"
          aria-label={t("common.create", { 0: valueLabel(modality) })}
        >
          {t("common.createLabel")}
        </h3>
        <CanvasSelect
          aria-label={t("canvas.creationOutputType")}
          value={modality}
          onValueChange={(value) => {
            onStart();
            setModality(value as CanvasGeneration["modality"]);
            setSettings((current) => (current?.count ? { count: current.count } : undefined));
          }}
          className="w-24"
          options={["image", "text", "video", "audio"].map((type) => ({
            value: type,
            label: displayName(type),
          }))}
        />
        <CloseButton
          size="icon-xs"
          className="ml-auto"
          aria-label={t("canvas.closeCreationForm")}
          onClick={onClose}
        />
      </div>
      <CanvasPromptInput
        inputRef={inputRef}
        aria-label={t("canvas.creativeDirection")}
        data-creation-prompt
        usage={usage}
        store={store}
        source={draft}
        maxLength={20_000}
        placeholder={promptHints[modality]}
        className="h-24 leading-6"
        onKeyDown={(event) => {
          if (
            !event.nativeEvent.isComposing &&
            event.key === "Enter" &&
            (event.metaKey || event.ctrlKey)
          ) {
            event.preventDefault();
            create();
          }
        }}
      />
      <CanvasCreationReferences
        document={document}
        inputs={inputs}
        usage={usage}
        uploading={uploading}
        onChange={(ids) => {
          onStart();
          onReferencesChange(ids);
        }}
        onUpload={() => {
          onStart();
          onUpload();
        }}
        onFiles={() => {
          onStart();
          onFiles();
        }}
      />
      <FollowFields
        store={store}
        follow={follow}
        change={setSettings}
        replace={(oldId, newId) => {
          setSettings((s) => remapFollow(s, oldId, newId));
          onReferencesChange(references.map((id) => (id === oldId ? newId : id)));
        }}
      />
      <div className="flex items-center gap-2 border-t border-border pt-2.5">
        <div className="flex min-w-0 flex-1 flex-wrap items-center gap-x-2">
          <Button
            size="sm"
            type="button"
            variant="ghost"
            aria-expanded={settingsOpen}
            aria-controls={settingsId}
            aria-label={t("canvas.creativeSettings")}
            className="gap-1.5 text-muted-foreground"
            onClick={() => {
              onStart();
              setSettingsOpen(!settingsOpen);
            }}
          >
            <SlidersHorizontal />
            <span className="hidden @min-[320px]/create:inline">
              {t("canvas.creativeSettings")}
            </span>
            <span className="@min-[320px]/create:hidden">{t("common.settings")}</span>
            <ChevronDown aria-hidden className={settingsOpen ? "rotate-180" : undefined} />
          </Button>
          {summary && !follow?.error && !follow?.pending && (
            <span
              className="min-w-0 max-w-full truncate text-caption text-muted-foreground"
              title={summary}
            >
              {summary}
            </span>
          )}
        </div>
        <Button
          className="gap-1.5"
          size="sm"
          type="submit"
          disabled={!canCreate}
          aria-keyshortcuts="Control+Enter Meta+Enter"
        >
          {t("common.generate")}
          <ArrowUpRight />
        </Button>
      </div>
      <div id={settingsId} hidden={!settingsOpen}>
        <CanvasCreativeSettings
          sessionId={store.sessionId}
          modality={modality}
          follow={follow}
          settings={settings}
          onChange={setSettings}
          server={serverRuns}
        />
      </div>
      {error && (
        <p role="alert" className="mt-2 text-xs text-destructive">
          {error}
        </p>
      )}
    </form>
  );
}

export function CanvasFinals({
  store,
  onUse,
}: {
  store: CanvasStore;
  onUse?: (items: CanvasItem[]) => void;
}) {
  const t = useMessages();

  const document = store.getSnapshot().document;
  const finals = document.items.flatMap((item) => {
    if (item.kind !== "generation" || !item.final_version) return [];
    const version = generationVersions(document, item).find(
      (version) => version.id === item.final_version,
    );
    return version ? [{ node: item, version }] : [];
  });
  const manager = useFileManager();
  const [error, setError] = useState("");
  const [copied, setCopied] = useState("");
  return (
    <Popover.Root>
      <Popover.Trigger asChild>
        <Button size="toolbar" variant="ghost" aria-label={t("canvas.finalDeliverables")}>
          <Flag />
          <span className="hidden @min-[600px]/canvas:inline">{t("common.finals")}</span>
          {finals.length || ""}
        </Button>
      </Popover.Trigger>
      <PopoverContent
        data-canvas-control
        aria-label={t("canvas.finalDeliverables")}
        align="end"
        className="w-[min(24rem,calc(100vw-2rem))] p-4"
      >
        <h3 className="text-sm font-medium">{t("canvas.finalDeliverables")}</h3>
        <p className="mt-1 text-xs text-muted-foreground">
          {t("canvas.onlyVersionsYouExplicitlyMarkAsFinalAppear")}
        </p>
        {!finals.length && (
          <p className="py-5 text-sm text-muted-foreground">
            {t("canvas.reviewAStepSResultsAndMarkA")}
          </p>
        )}
        {finals.map(({ node, version }) => {
          const file = versionFile(document, version);
          const available = !!file || version.text !== undefined;
          return (
            <section key={node.id} className="mt-4 border-t border-border pt-3">
              <h4 className="truncate text-xs font-medium">
                {file?.file.name ??
                  `${valueLabel(node.modality)} · ${t("common.version", { 0: generationVersions(document, node).findIndex((entry) => entry.id === version.id) + 1 })}`}
              </h4>
              {version.text !== undefined ? (
                <Markdown
                  className="canvas-markdown mt-1 max-h-24 overflow-auto text-muted-foreground"
                  content={version.text}
                />
              ) : (
                <p className="mt-1 line-clamp-3 whitespace-pre-wrap break-words text-xs text-muted-foreground">
                  {version.prompt}
                </p>
              )}
              {!available && (
                <p role="alert" className="mt-2 text-xs text-destructive">
                  {t("canvas.theReferencedFileIsUnavailable")}
                </p>
              )}
              <div className="mt-2 flex flex-wrap gap-1">
                {file && (
                  <Button
                    size="xs"
                    variant="outline"
                    onClick={() => manager?.openCanvas?.({ itemId: file.id, file: file.file })}
                  >
                    {t("canvas.openDownload")}
                  </Button>
                )}
                {version.text !== undefined && (
                  <Button
                    size="xs"
                    variant="outline"
                    onClick={() => {
                      navigator.clipboard
                        .writeText(version.text as string)
                        .then(() => setCopied(version.id))
                        .catch((failure) => setError(errorMessage(failure)));
                    }}
                  >
                    <Copy />
                    {copied === version.id ? t("common.copied") : t("common.copyText")}
                  </Button>
                )}
                {onUse && available && (
                  <Button
                    size="xs"
                    variant="ghost"
                    onClick={() =>
                      onUse(
                        file
                          ? [file]
                          : [
                              {
                                id: node.id,
                                kind: "note",
                                text: version.text ?? "",
                                x: 0,
                                y: 0,
                                width: 280,
                                height: 220,
                              },
                            ],
                      )
                    }
                  >
                    <MessageCirclePlus />
                    {t("canvas.useFinalInMessage")}
                  </Button>
                )}
              </div>
            </section>
          );
        })}
        {error && (
          <p role="alert" className="mt-2 text-xs text-destructive">
            {error}
          </p>
        )}
      </PopoverContent>
    </Popover.Root>
  );
}
