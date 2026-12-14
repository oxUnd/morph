import * as Popover from "@radix-ui/react-popover";
import { ArrowUpRight, Copy, Flag, SlidersHorizontal, X } from "lucide-react";
import { useState } from "react";
import { Markdown } from "@/components/markdown";
import { Textarea } from "@/components/ui/textarea";
import { errorMessage } from "@/lib/api";
import type { CanvasItem } from "@/lib/canvas";
import {
  type CanvasGeneration,
  canvasReferenceLabel,
  creativeStep,
  generationVersions,
  versionFile,
} from "@/lib/canvas-creative";
import type { CanvasStore } from "@/lib/canvas-store";
import { useFileManager } from "@/lib/file-context";
import { CanvasButton as Button } from "./canvas-button";
import { CanvasSummary } from "./canvas-fields";
import { outputIcons, promptHints } from "./canvas-prompt";
import { type ModelCatalog, ReferenceMeter, selectedUsage } from "./canvas-reference-limits";
import { CanvasSelect } from "./canvas-select";
import { CanvasCreativeSettings } from "./canvas-settings";

export function CanvasCreation({
  catalog,
  store,
  references,
  onCreated,
  onClose,
}: {
  store: CanvasStore;
  references: string[];
  catalog?: ModelCatalog;
  onCreated: (id: string) => void;
  onClose: () => void;
}) {
  const [direction, setDirection] = useState("");
  const [modality, setModality] = useState<CanvasGeneration["modality"]>("image");
  const [error, setError] = useState("");
  const [settings, setSettings] = useState<CanvasGeneration["settings"]>();
  const inputs = store
    .getSnapshot()
    .document.items.filter((item) => references.includes(item.id) && item.kind !== "frame");
  const usage = selectedUsage(catalog, modality, settings, inputs);
  const OutputIcon = outputIcons[modality];
  function create() {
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
      className="absolute inset-x-4 bottom-16 z-20 mx-auto max-h-[calc(100%-6rem)] max-w-xl overflow-y-auto rounded-2xl bg-card p-4 shadow-xl ring-1 ring-border focus-within:ring-primary/50"
      onSubmit={(event) => {
        event.preventDefault();
        if (direction.trim() && !usage?.error) create();
      }}
    >
      <div className="mb-3 flex items-center gap-2">
        <OutputIcon className="size-5 text-primary" />
        <h3 className="flex-1 text-sm font-semibold">Create {modality}</h3>
        <Button
          type="button"
          size="icon-sm"
          variant="ghost"
          aria-label="Close creation form"
          onClick={onClose}
        >
          <X />
        </Button>
      </div>
      {inputs.length > 0 && (
        <fieldset
          aria-label="Selected creation references"
          className="mb-2 flex min-w-0 flex-wrap gap-1"
        >
          {inputs.map((item) => (
            <span
              key={item.id}
              className="max-w-40 truncate rounded bg-muted px-2 py-1 text-[11px]"
              title={canvasReferenceLabel(item)}
            >
              {canvasReferenceLabel(item)}
            </span>
          ))}
        </fieldset>
      )}
      <ReferenceMeter usage={usage} />
      <Textarea
        aria-label="Creative direction"
        value={direction}
        maxLength={20_000}
        onChange={(event) => setDirection(event.target.value)}
        placeholder={promptHints[modality]}
        className="block h-24 w-full resize-none rounded-lg bg-muted/45 px-3 py-2.5 text-sm leading-6 caret-primary outline-none placeholder:text-muted-foreground focus-visible:ring-1 focus-visible:ring-ring"
        onKeyDown={(event) => {
          if (event.key === "Enter" && (event.metaKey || event.ctrlKey)) {
            event.preventDefault();
            if (direction.trim() && !usage?.error) create();
          }
        }}
      />
      <div className="mt-3 flex flex-wrap items-center gap-2">
        <CanvasSelect
          aria-label="Creation output type"
          value={modality}
          onValueChange={(value) => {
            setModality(value as CanvasGeneration["modality"]);
            setSettings((current) => ({
              ...current,
              model: undefined,
              model_key: undefined,
              size: undefined,
              duration: undefined,
            }));
          }}
          className="w-24 shrink-0"
          options={["image", "text", "video", "audio"].map((type) => ({
            value: type,
            label: type[0].toUpperCase() + type.slice(1),
          }))}
        />
        <Button
          className="ml-auto h-8 gap-1.5 rounded-lg px-3 text-xs"
          size="sm"
          type="submit"
          disabled={!direction.trim() || !!usage?.error}
        >
          Generate
          <ArrowUpRight />
        </Button>
      </div>
      <details className="mt-3 border-t border-border pt-2 text-[11px]">
        <CanvasSummary>
          <SlidersHorizontal className="size-3.5" />
          Creative settings
        </CanvasSummary>
        <div className="pt-3">
          <CanvasCreativeSettings
            sessionId={store.sessionId}
            modality={modality}
            settings={settings}
            onChange={setSettings}
            server={store.getSnapshot().serverRuns}
          />
        </div>
      </details>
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
