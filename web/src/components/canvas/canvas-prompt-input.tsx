import * as Popover from "@radix-ui/react-popover";
import { Check } from "lucide-react";
import { type ComponentProps, useId, useLayoutEffect, useState } from "react";
import { FileThumbnail } from "@/components/files/file-thumbnail";
import { PopoverContent } from "@/components/ui/popover";
import { useMessages, valueLabel } from "@/i18n";
import { type CanvasDocument, type CanvasItem, canvasOutputType } from "@/lib/canvas";
import {
  type CanvasGeneration,
  canvasBoardItems,
  canvasInputLabel,
  canvasReferenceLabel,
  currentVersion,
  generationVersions,
  versionFile,
} from "@/lib/canvas-creative";
import type { CanvasStore } from "@/lib/canvas-store";
import { addWorkflowInput, itemIcon, workflowInputs } from "./canvas-input-menu";
import type { ReferenceUsage } from "./canvas-reference-limits";
import { CanvasTextarea } from "./canvas-textarea";

export type CanvasPromptDraft = {
  value: string;
  onText: (text: string) => void;
  references: string[];
  onReferencesChange: (ids: string[]) => void;
};

type Props = Omit<ComponentProps<typeof CanvasTextarea>, "value" | "onText"> & {
  store: CanvasStore;
  usage?: ReferenceUsage;
  source: { node: CanvasGeneration; blocked: string[] } | CanvasPromptDraft;
};

function mentionAt(input: HTMLTextAreaElement) {
  const end = input.selectionEnd;
  if (input.selectionStart !== end) return;
  // Allow Chinese text immediately before @, but leave email addresses alone.
  const match = /(?:^|[^\w@.])@([^\r\n@]{0,200})$/u.exec(input.value.slice(0, end));
  if (match) return { start: end - match[1].length - 1, end, query: match[1] };
}

function mentionOptions(
  document: CanvasDocument,
  source: Props["source"],
  usage: ReferenceUsage,
  query: string,
) {
  const { connected, downstream } =
    "node" in source
      ? workflowInputs(document, source.node.id)
      : { connected: new Set(source.references), downstream: new Set<string>() };
  const search = query.toLocaleLowerCase();
  return canvasBoardItems(document)
    .flatMap((item) => {
      if (item.kind === "frame" || downstream.has(item.id)) return [];
      const attached = connected.has(item.id);
      if (!attached && usage?.blocked(item)) return [];
      if (!attached && "node" in source && (item.locked || source.blocked.includes(item.id)))
        return [];
      const label = canvasInputLabel(item)
        .replace(/[\r\n]+/g, " ")
        .slice(0, 200);
      const type = valueLabel(canvasOutputType(item));
      const name = label.toLocaleLowerCase();
      const rank =
        !search || name === search
          ? 0
          : name.startsWith(search)
            ? 1
            : name.includes(search)
              ? 2
              : 3;
      if (
        rank === 3 &&
        ![type, item.id, canvasReferenceLabel(item)].some((part) =>
          part.toLocaleLowerCase().includes(search),
        )
      )
        return [];
      const detail =
        item.kind === "generation"
          ? item.prompt
          : item.kind === "note"
            ? item.text
            : item.file.name;
      return [{ item, label, type, detail: detail.trim().slice(0, 100), attached, rank }];
    })
    .sort((a, b) => a.rank - b.rank);
}

export function CanvasPromptInput({ store, usage, inputRef, onKeyDown, source, ...props }: Props) {
  const t = useMessages();
  const id = useId();
  const [mention, setMention] = useState<ReturnType<typeof mentionAt>>();
  const [highlight, setHighlight] = useState(0);
  const { document, role } = store.getSnapshot();
  const value = "node" in source ? source.node.prompt : source.value;
  const searching =
    !props.disabled && mention && value.slice(mention.start, mention.end) === `@${mention.query}`;
  const matches = searching ? mentionOptions(document, source, usage, mention.query) : [];
  // A space may be part of a name. After completing a mention, ordinary
  // prose must not keep the menu open or intercept the submit shortcut.
  const open = searching && (matches.length > 0 || !/\s/u.test(mention.query));
  const options = matches.slice(0, 20);
  const active = Math.min(highlight, options.length - 1);
  useLayoutEffect(() => {
    if (active >= 0)
      window.document.getElementById(`${id}-${active}`)?.scrollIntoView?.({ block: "nearest" });
  }, [id, active]);

  function updateMention() {
    setHighlight(0);
    setMention(inputRef.current ? mentionAt(inputRef.current) : undefined);
  }
  function change(text: string, addition?: CanvasItem) {
    if ("node" in source) {
      const target = source.node.id;
      const next = addition ? addWorkflowInput(document, target, addition) : document;
      store.change(
        {
          ...next,
          items: next.items.map((item) =>
            item.id === target && item.kind === "generation" ? { ...item, prompt: text } : item,
          ),
        },
        addition ? undefined : `direction:${target}`,
      );
    } else {
      source.onText(text);
      if (addition) source.onReferencesChange([...source.references, addition.id]);
    }
  }
  function pick(option: (typeof options)[number]) {
    const input = inputRef.current;
    if (!input || !mention || !open || input.value !== value) return;
    const next = value[mention.end] ?? "";
    const token = `@${option.label}${/[\s\p{P}]/u.test(next) ? "" : " "}`;
    if (value.length - (mention.end - mention.start) + token.length > input.maxLength) {
      input.setCustomValidity(t("canvas.theCombinedTextIsTooLongShortenThe"));
      input.reportValidity();
      input.setCustomValidity("");
      return;
    }
    input.focus({ preventScroll: true });
    input.setRangeText(token, mention.start, mention.end, "end");
    setMention(undefined);
    change(input.value, option.attached ? undefined : option.item);
  }
  return (
    <Popover.Root
      open={!!open}
      onOpenChange={(show) => {
        if (!show) setMention(undefined);
      }}
    >
      <Popover.Anchor virtualRef={inputRef} />
      <CanvasTextarea
        {...props}
        inputRef={inputRef}
        value={value}
        aria-autocomplete="list"
        aria-controls={open ? id : undefined}
        aria-activedescendant={active >= 0 ? `${id}-${active}` : undefined}
        onText={(text) => {
          change(text);
          updateMention();
        }}
        onCompositionStart={() => setMention(undefined)}
        onClick={updateMention}
        onBlur={() => setMention(undefined)}
        onKeyUp={(event) => {
          if (
            !event.nativeEvent.isComposing &&
            ["ArrowLeft", "ArrowRight", "Home", "End"].includes(event.key)
          )
            updateMention();
        }}
        onKeyDown={(event) => {
          if (event.nativeEvent.isComposing) return;
          if (
            open &&
            ["Escape", "ArrowUp", "ArrowDown", "Enter", "Tab"].includes(event.key) &&
            !(event.key === "Tab" && (active < 0 || event.shiftKey))
          ) {
            event.preventDefault();
            event.stopPropagation();
            if (event.key === "Escape") setMention(undefined);
            else if (event.key === "ArrowDown" || event.key === "ArrowUp") {
              if (options.length)
                setHighlight(
                  (active + (event.key === "ArrowDown" ? 1 : -1) + options.length) % options.length,
                );
            } else if (active >= 0) pick(options[active]);
            return;
          }
          onKeyDown?.(event);
        }}
      />
      <PopoverContent
        id={id}
        role="listbox"
        aria-label={t("canvas.matchingCanvasCards")}
        data-canvas-control
        align="start"
        side="top"
        className="w-80 max-h-[min(18rem,var(--radix-popover-content-available-height))] p-1"
        onOpenAutoFocus={(event) => event.preventDefault()}
        onCloseAutoFocus={(event) => event.preventDefault()}
        onEscapeKeyDown={(event) => event.preventDefault()}
        onPointerDownOutside={(event) => {
          if (event.target === inputRef.current) event.preventDefault();
        }}
      >
        {options.map(({ item, label, type, detail, attached }, index) => {
          const Icon = itemIcon(item);
          const outputs = store.getOutputIndex();
          const asset =
            item.kind === "file"
              ? item
              : item.kind === "generation"
                ? versionFile(
                    document,
                    currentVersion(document, item, generationVersions(document, item, outputs)),
                    outputs,
                  )
                : undefined;
          return (
            <button
              key={item.id}
              id={`${id}-${index}`}
              type="button"
              role="option"
              aria-selected={index === active}
              tabIndex={-1}
              className="flex w-full items-center gap-2 rounded-md px-2 py-1.5 text-left text-xs hover:bg-muted aria-selected:bg-accent"
              onMouseDown={(event) => event.preventDefault()}
              onClick={() => pick(options[index])}
              title={`${label} · ${item.id}`}
            >
              {asset && role === "owner" ? (
                <FileThumbnail
                  sessionId={store.sessionId}
                  file={asset.file}
                  className="size-8 shrink-0 rounded"
                  showVideoBadge={false}
                />
              ) : (
                <span className="grid size-8 shrink-0 place-items-center rounded bg-muted text-primary">
                  <Icon className="size-4" />
                </span>
              )}
              <span className="min-w-0 flex-1">
                <span className="block truncate font-medium">{label}</span>
                <span className="block truncate text-caption text-muted-foreground">
                  {type} · {item.id.slice(0, 8)}
                  {detail && detail !== label && ` · ${detail}`}
                </span>
              </span>
              {attached && (
                <Check
                  className="size-3.5 shrink-0 text-primary"
                  aria-label={t("common.selected")}
                />
              )}
            </button>
          );
        })}
        {!options.length && (
          <p role="status" className="p-2 text-xs text-muted-foreground">
            {t("canvas.noMatchingCards")}
          </p>
        )}
        {matches.length > options.length && (
          <p className="p-2 text-xs text-muted-foreground">
            {t("chat.typeMoreToNarrowTheResults")}
          </p>
        )}
      </PopoverContent>
    </Popover.Root>
  );
}
