import * as Popover from "@radix-ui/react-popover";
import { ArrowUpRight, ChevronDown, Copy, Flag, SlidersHorizontal, X } from "lucide-react";
import { useId, useState } from "react";
import { Markdown } from "@/components/markdown";
import { Textarea } from "@/components/ui/textarea";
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
import { CanvasButton as Button } from "./canvas-button";
import { CanvasCreationReferences } from "./canvas-creation-references";
import { FollowFields, remapFollow, useCanvasFollow } from "./canvas-follow";
import { outputIcons, promptHints } from "./canvas-prompt";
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
    settings?.count && settings.count > 1 ? `${settings.count} results` : "",
    model?.key,
  ]
    .filter(Boolean)
    .join(" · ");
}

export function CanvasCreation({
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
}: {
  store: CanvasStore;
  references: string[];
  onReferencesChange: (ids: string[]) => void;
  onStart: () => void;
  onUpload: () => void;
  onFiles: () => void;
  uploading: boolean;
  catalog?: ModelCatalog;
  onCreated: (id: string) => void;
  onClose: () => void;
}) {
  const [direction, setDirection] = useState("");
  const [modality, setModality] = useState<CanvasGeneration["modality"]>("image");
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
    !!direction.trim() && !usage?.error && !uploading && !follow?.pending && !follow?.error;
  const OutputIcon = outputIcons[modality];
  function create() {
    if (!canCreate) return;
    try {
      const next = creativeStep(
        store.getSnapshot().document,
        references,
        modality,
        direction.trim(),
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
      aria-label="Create with Morph"
      data-canvas-control
      className="@container/create absolute inset-x-3 bottom-16 z-20 mx-auto grid max-h-[calc(100%-6rem)] max-w-xl grid-cols-1 gap-2.5 overflow-y-auto overscroll-contain rounded-xl bg-card p-3 shadow-xl ring-1 ring-border focus-within:ring-primary/50 @min-[480px]/canvas:p-4"
      onSubmit={(event) => {
        event.preventDefault();
        create();
      }}
    >
      <div className="flex items-center gap-2">
        <OutputIcon className="size-4 text-primary" />
        <h3 className="text-sm font-semibold" aria-label={`Create ${modality}`}>
          Create
        </h3>
        <CanvasSelect
          aria-label="Creation output type"
          value={modality}
          onValueChange={(value) => {
            onStart();
            setModality(value as CanvasGeneration["modality"]);
            setSettings((current) => (current?.count ? { count: current.count } : undefined));
          }}
          className="w-24 [&>button]:h-7 [&>button]:border-border [&>button]:text-xs"
          options={["image", "text", "video", "audio"].map((type) => ({
            value: type,
            label: type[0].toUpperCase() + type.slice(1),
          }))}
        />
        <Button
          type="button"
          size="icon-sm"
          variant="ghost"
          className="ml-auto"
          aria-label="Close creation form"
          onClick={onClose}
        >
          <X />
        </Button>
      </div>
      <Textarea
        aria-label="Creative direction"
        data-creation-prompt
        value={direction}
        maxLength={20_000}
        onChange={(event) => {
          onStart();
          setDirection(event.target.value);
        }}
        placeholder={promptHints[modality]}
        className="block h-24 w-full resize-none rounded-lg bg-muted/45 px-3 py-2.5 text-sm leading-6 caret-primary outline-none placeholder:text-muted-foreground focus-visible:ring-1 focus-visible:ring-ring"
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
            type="button"
            variant="ghost"
            aria-expanded={settingsOpen}
            aria-controls={settingsId}
            aria-label="Creative settings"
            className="h-8 gap-1.5 text-xs text-muted-foreground"
            onClick={() => {
              onStart();
              setSettingsOpen(!settingsOpen);
            }}
          >
            <SlidersHorizontal />
            <span className="hidden @min-[320px]/create:inline">Creative settings</span>
            <span className="@min-[320px]/create:hidden">Settings</span>
            <ChevronDown aria-hidden className={settingsOpen ? "rotate-180" : undefined} />
          </Button>
          {summary && !follow?.error && !follow?.pending && (
            <span
              className="min-w-0 max-w-full truncate text-[11px] text-muted-foreground"
              title={summary}
            >
              {summary}
            </span>
          )}
        </div>
        <Button
          className="h-8 gap-1.5 rounded-md px-3 text-xs"
          size="sm"
          type="submit"
          disabled={!canCreate}
          aria-keyshortcuts="Control+Enter Meta+Enter"
        >
          Generate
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
        <Button size="sm" variant="ghost" aria-label="Final deliverables">
          <Flag />
          <span className="hidden @min-[600px]/canvas:inline">Finals</span>
          {finals.length || ""}
        </Button>
      </Popover.Trigger>
      <Popover.Portal>
        <Popover.Content
          data-canvas-control
          aria-label="Final deliverables"
          sideOffset={8}
          collisionPadding={12}
          align="end"
          className="z-50 max-h-[var(--radix-popover-content-available-height)] w-[min(24rem,calc(100vw-2rem))] overflow-auto overscroll-contain rounded-xl border border-border bg-popover p-4 shadow-lg outline-none"
        >
          <h3 className="text-sm font-medium">Final deliverables</h3>
          <p className="mt-1 text-xs text-muted-foreground">
            Only versions you explicitly mark as final appear here.
          </p>
          {!finals.length && (
            <p className="py-5 text-sm text-muted-foreground">
              Review a step’s results and mark a version final.
            </p>
          )}
          {finals.map(({ node, version }) => {
            const file = versionFile(document, version);
            const available = !!file || version.text !== undefined;
            return (
              <section key={node.id} className="mt-4 border-t border-border pt-3">
                <h4 className="truncate text-xs font-medium">
                  {file?.file.name ??
                    `${node.modality} · Version ${generationVersions(document, node).findIndex((entry) => entry.id === version.id) + 1}`}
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
                    The referenced file is unavailable.
                  </p>
                )}
                <div className="mt-2 flex flex-wrap gap-1">
                  {file && (
                    <Button
                      size="sm"
                      variant="outline"
                      onClick={() => manager?.openCanvas?.({ itemId: file.id, file: file.file })}
                    >
                      Open / download
                    </Button>
                  )}
                  {version.text !== undefined && (
                    <Button
                      size="sm"
                      variant="outline"
                      onClick={() => {
                        navigator.clipboard
                          .writeText(version.text as string)
                          .then(() => setCopied(version.id))
                          .catch((failure) => setError(errorMessage(failure)));
                      }}
                    >
                      <Copy />
                      {copied === version.id ? "Copied" : "Copy text"}
                    </Button>
                  )}
                  {onUse && available && (
                    <Button
                      size="sm"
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
                      Use final in message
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
        </Popover.Content>
      </Popover.Portal>
    </Popover.Root>
  );
}
