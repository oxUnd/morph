import { useQuery } from "@tanstack/react-query";
import { Folder } from "lucide-react";
import {
  type ClipboardEvent,
  type KeyboardEvent,
  type Ref,
  useContext,
  useEffect,
  useId,
  useImperativeHandle,
  useLayoutEffect,
  useRef,
  useState,
  useSyncExternalStore,
} from "react";
import { createPortal } from "react-dom";
import { FileHoverPreview, InlineFile, isVisualFile } from "@/components/files/file-hover-preview";
import { FileThumbnail } from "@/components/files/file-thumbnail";
import { useFilePages } from "@/hooks/use-file-pages";
import { useMessages, valueLabel } from "@/i18n";
import { api } from "@/lib/api";
import { fileMentionQuery, fileMentions } from "@/lib/file-mentions";
import { fileUri, type ManagedFile } from "@/lib/files";
import {
  canvasInputResources,
  canvasUri,
  type DraftResource,
  fileResource,
  type InputResource,
  resourceMention,
  resourceMentions,
} from "@/lib/input-resources";
import type { DraftFile } from "@/lib/message-files";
import { SessionStreamContext } from "@/lib/session-stream-context";
import { ResourceIcon } from "./resource-link";

function editorText(node: Node): string {
  if (node.nodeType === Node.TEXT_NODE) return node.textContent ?? "";
  if (node instanceof HTMLElement) {
    if (node.dataset.fileMention) return node.dataset.fileMention;
    if (node.tagName === "BR") {
      const placeholder =
        !node.nextSibling && (!node.previousSibling || node.previousSibling.nodeName === "BR");
      return placeholder ? "" : "\n";
    }
  }
  let text = "";
  for (const child of node.childNodes) {
    const block = child instanceof HTMLElement && /^(DIV|P)$/.test(child.tagName);
    if (block && text && !text.endsWith("\n")) text += "\n";
    text += editorText(child);
    if (block && child.nextSibling && !text.endsWith("\n")) text += "\n";
  }
  return text;
}

function renderDraft(editor: HTMLElement, value: string) {
  const nodes: Node[] = [];
  let offset = 0;
  for (const mention of resourceMentions(value)) {
    if (mention.start > offset)
      nodes.push(document.createTextNode(value.slice(offset, mention.start)));
    const chip = document.createElement("span");
    chip.setAttribute("contenteditable", "false");
    chip.dataset.fileMention = mention.raw;
    chip.className =
      "inline-block max-w-full truncate align-bottom rounded border border-primary/20 bg-primary/5 px-1 text-primary";
    chip.textContent = `@${mention.name}`;
    if (isVisualFile(mention.reference)) {
      chip.className =
        "inline-flex max-w-full items-center align-middle rounded border border-primary/20 bg-primary/5 px-1 text-primary has-[[data-preview-open]]:border-primary has-[[data-preview-open]]:bg-primary/10";
      chip.dataset.visualMention = "";
    } else chip.title = mention.resource.uri;
    nodes.push(chip);
    offset = mention.end;
  }
  if (offset < value.length) nodes.push(document.createTextNode(value.slice(offset)));
  editor.replaceChildren(...nodes);
}

function draftRange(editor: HTMLElement, offset: number) {
  const range = document.createRange();
  function locate(node: Node): boolean {
    if (
      node.nodeType === Node.TEXT_NODE ||
      (node instanceof HTMLElement && (node.dataset.fileMention || node.tagName === "BR"))
    ) {
      const before = document.createRange();
      before.selectNodeContents(editor);
      before.setEndBefore(node);
      const start = editorText(before.cloneContents()).length;
      const length = editorText(node).length;
      if (offset >= start && offset <= start + length) {
        if (node.nodeType === Node.TEXT_NODE) range.setStart(node, offset - start);
        else if (offset === start) range.setStartBefore(node);
        else range.setStartAfter(node);
        return true;
      }
      return false;
    }
    for (const child of node.childNodes) if (locate(child)) return true;
    return false;
  }
  if (locate(editor)) range.collapse(true);
  else {
    range.selectNodeContents(editor);
    range.collapse(false);
  }
  return range;
}

function setCaret(editor: HTMLElement, offset: number) {
  const range = draftRange(editor, offset);
  window.getSelection()?.removeAllRanges();
  window.getSelection()?.addRange(range);
}

interface PickerHandle {
  keyDown: (event: KeyboardEvent<HTMLElement>) => boolean;
}
interface PickerProps {
  id: string;
  query: string;
  sessionId?: string;
  files: DraftFile[];
  resources?: DraftResource[];
  onPick: (resource: InputResource) => void;
  refocusEditor: () => void;
  onActive: (id: string | undefined) => void;
  ref: Ref<PickerHandle>;
}

type PickerNavigation = Pick<PickerProps, "id" | "query" | "onActive" | "ref">;

function usePicker(
  { id, query, onActive, ref }: PickerNavigation,
  count: number,
  choose: (index: number) => void,
  blockEmpty: boolean,
) {
  const [selected, setSelected] = useState(0);
  const active = Math.min(selected, Math.max(0, count - 1));
  // biome-ignore lint/correctness/useExhaustiveDependencies: reset the highlighted option when the search changes
  useLayoutEffect(() => setSelected(0), [query]);
  useLayoutEffect(() => {
    onActive(count ? `${id}-${active}` : undefined);
  }, [id, active, count, onActive]);
  useImperativeHandle(ref, () => ({
    keyDown(event) {
      if (event.key === "ArrowDown" || event.key === "ArrowUp") {
        event.preventDefault();
        setSelected((active + (event.key === "ArrowDown" ? 1 : -1) + count) % (count || 1));
        return true;
      }
      if (event.key === "Enter" || event.key === "Tab") {
        if (count) {
          event.preventDefault();
          choose(active);
        } else if (blockEmpty && event.key === "Enter") event.preventDefault();
        return (blockEmpty && event.key === "Enter") || !!count;
      }
      return false;
    },
  }));
  useLayoutEffect(() => {
    document.getElementById(`${id}-${active}`)?.scrollIntoView?.({ block: "nearest" });
  }, [id, active]);
  return active;
}

function SkillOptions(props: PickerNavigation & { onPick: (name: string) => void }) {
  const t = useMessages();
  const { data, isPending, isError } = useQuery({
    queryKey: ["skills"],
    queryFn: ({ signal }) => api.skills(signal),
    staleTime: 30000,
    retry: false,
  });
  const options = (data?.skills ?? [])
    .filter(
      (skill) =>
        skill.enabled &&
        /^[\p{L}\p{M}\p{N}_-]+$/u.test(skill.name) &&
        skill.name.startsWith(props.query),
    )
    .sort((a, b) => a.name.localeCompare(b.name));
  const active = usePicker(
    props,
    options.length,
    (index) => props.onPick(options[index].name),
    false,
  );
  return (
    <div
      id={props.id}
      role="listbox"
      aria-label={t("chat.chooseSkill")}
      className="absolute inset-x-0 bottom-full z-30 mb-2 max-h-[min(16rem,40dvh)] overflow-auto overscroll-contain rounded-md border border-border bg-background p-1 shadow-md"
    >
      {options.map((skill, index) => (
        <div
          key={skill.name}
          id={`${props.id}-${index}`}
          role="option"
          tabIndex={-1}
          aria-selected={index === active}
          onMouseDown={(event) => event.preventDefault()}
          onClick={() => props.onPick(skill.name)}
          onKeyDown={(event) => {
            if (event.key === "Enter") props.onPick(skill.name);
          }}
          className={`cursor-pointer rounded px-2 py-1.5 text-sm ${active === index ? "bg-muted" : "hover:bg-muted"}`}
        >
          <div className="truncate font-medium">${skill.name}</div>
          <div className="truncate text-xs text-muted-foreground">{skill.description}</div>
        </div>
      ))}
      {!options.length && (
        <p role="status" className="px-2 py-3 text-xs text-muted-foreground">
          {isPending
            ? t("chat.loadingSkills")
            : isError
              ? t("chat.skillsUnavailable")
              : t("chat.noMatchingSkills")}
        </p>
      )}
    </div>
  );
}

function MentionOptions({
  id,
  query,
  sessionId,
  files,
  resources = [],
  onPick,
  refocusEditor,
  onActive,
  ref,
  history = [],
  historyResources = [],
  loadMore,
  pending = false,
  error = false,
}: PickerProps & {
  history?: ManagedFile[];
  historyResources?: InputResource[];
  loadMore?: () => void;
  pending?: boolean;
  error?: boolean;
}) {
  const t = useMessages();

  const candidates = new Map<string, { resource: InputResource; attached: boolean }>();
  for (const { file } of files)
    candidates.set(fileResource(file).uri, { resource: fileResource(file), attached: true });
  for (const { resource } of resources) candidates.set(resource.uri, { resource, attached: true });
  for (const file of history)
    if (!candidates.has(fileResource(file).uri))
      candidates.set(fileResource(file).uri, { resource: fileResource(file), attached: false });
  for (const resource of historyResources)
    if (!candidates.has(resource.uri)) candidates.set(resource.uri, { resource, attached: false });
  const fileOnly = /^(?:morph-file|files):\/\//.test(query);
  const canvasOnly = /^(?:morph-canvas|canvas):\/\//.test(query);
  const search = query
    .replace(/^(?:morph-file|files|morph-canvas|canvas):\/\//, "")
    .toLocaleLowerCase()
    .trim();
  const matches = [...candidates.values()].filter(
    ({ resource }) =>
      (!fileOnly || resource.uri.startsWith("morph-file://")) &&
      (!canvasOnly || resource.uri.startsWith("morph-canvas://")) &&
      `${resource.name} ${resource.uri} ${resource.file?.path ?? ""}`
        .toLocaleLowerCase()
        .includes(search),
  );
  const options = matches.slice(0, 20);
  const active = usePicker(
    { ref, id, query, onActive },
    options.length,
    (index) => onPick(options[index].resource),
    true,
  );
  return (
    <div className="absolute inset-x-0 bottom-full z-30 mb-2 overflow-hidden rounded-md border border-border bg-background shadow-md">
      <div
        id={id}
        role="listbox"
        aria-label={t("chat.mentionAResource")}
        className="max-h-[min(16rem,40dvh)] overflow-auto overscroll-contain p-1"
      >
        {options.map(({ resource, attached }, index) => (
          <div
            key={resource.uri}
            id={`${id}-${index}`}
            role="option"
            aria-selected={active === index}
            tabIndex={-1}
            className={`flex cursor-pointer items-center gap-2 rounded px-2 py-1.5 text-sm ${active === index ? "bg-muted" : "hover:bg-muted"}`}
            onMouseDown={(event) => event.preventDefault()}
            onClick={() => onPick(resource)}
            onKeyDown={(event) => {
              if (event.key === "Enter") onPick(resource);
            }}
          >
            {resource.file?.type === "directory" ? (
              <Folder className="size-4 shrink-0 text-muted-foreground" />
            ) : sessionId && resource.file ? (
              <FileHoverPreview sessionId={sessionId} reference={resource.file} option>
                <FileThumbnail sessionId={sessionId} file={resource.file} />
              </FileHoverPreview>
            ) : (
              <ResourceIcon kind={resource.kind} className="size-4" />
            )}
            <span className="min-w-0 flex-1">
              <span className="block truncate">{resource.name}</span>
              <span className="block truncate text-xs text-muted-foreground">
                {attached ? t("common.attached") : ""}
                {valueLabel(resource.file?.type === "directory" ? "folder" : resource.kind)}
                {resource.count !== undefined ? t("canvas.cards", { count: resource.count }) : ""} ·{" "}
                {resource.file ? `${resource.file.root}/${resource.file.path}` : resource.uri}
              </span>
            </span>
          </div>
        ))}
        {!options.length && (
          <p role="status" className="px-2 py-3 text-xs text-muted-foreground">
            {pending
              ? t("chat.loadingConversationFiles")
              : error
                ? t("chat.couldNotLoadConversationFiles")
                : t("chat.noMatchingResources")}
          </p>
        )}
      </div>
      {(loadMore || matches.length > options.length) && (
        <div className="border-t border-border px-3 py-2 text-xs text-muted-foreground">
          {matches.length > options.length && <p>{t("chat.typeMoreToNarrowTheResults")}</p>}
          {loadMore && (
            <button
              type="button"
              disabled={pending}
              className="text-primary disabled:opacity-50"
              onMouseDown={(event) => event.preventDefault()}
              onClick={() => {
                refocusEditor();
                loadMore();
              }}
            >
              {pending ? t("common.loading") : t("chat.loadEarlierFiles")}
            </button>
          )}
        </div>
      )}
    </div>
  );
}

function SessionMentionOptions(props: PickerProps & { sessionId: string }) {
  const t = useMessages();

  const streams = useContext(SessionStreamContext);
  const store = streams?.get(props.sessionId).canvas;
  const empty = () => undefined;
  const state = useSyncExternalStore(
    store?.subscribe ?? (() => empty),
    store?.getSnapshot ?? empty,
  );
  const address = /^(?:morph-file|files):\/\/(.*)/.exec(props.query)?.[1];
  const parts = address?.split("/") ?? [];
  const root = parts[0] === "output" ? "output" : "workspace";
  if (parts[0] === "workspace" || parts[0] === "output") parts.shift();
  let path = parts.slice(0, -1).join("/");
  try {
    path = decodeURIComponent(path);
  } catch {
    path = "";
  }
  const pages = useFilePages(
    props.sessionId,
    address !== undefined ? root : "mentions",
    root,
    path,
    !/^(?:morph-canvas|canvas):\/\//.test(props.query),
  );
  useEffect(() => {
    if (address === undefined) {
      if (store?.getSnapshot().ready) void store.sync();
      else void store?.load();
    }
  }, [store, address]);
  const templates = useQuery({
    queryKey: ["canvas-templates", props.sessionId],
    queryFn: () => api.canvasResources(props.sessionId, "template"),
    enabled: !!state?.serverRuns && address === undefined,
    retry: false,
  });
  const canvas = state?.ready
    ? [
        {
          uri: canvasUri({ session: props.sessionId }),
          name: t("common.entireCanvas"),
          kind: "canvas" as const,
          count: canvasInputResources(state.document, props.sessionId).length,
        },
        ...canvasInputResources(state.document, props.sessionId),
        ...(templates.data?.items.flatMap((template) => [
          {
            uri: canvasUri({ session: props.sessionId, template: template.id }),
            name: template.name ?? template.value?.name ?? t("chat.canvasTemplate"),
            kind: "template" as const,
            count: template.value?.document?.items.length,
          },
          ...(template.value?.document
            ? canvasInputResources(template.value?.document, props.sessionId).map((resource) => ({
                ...resource,
                uri: resource.uri.replace(
                  `/${props.sessionId}/`,
                  `/${props.sessionId}/templates/${template.id}/`,
                ),
                name: `${template.name ?? template.value?.name} / ${resource.name}`,
              }))
            : []),
        ]) ?? []),
      ]
    : [];
  return (
    <MentionOptions
      {...props}
      history={pages.entries}
      historyResources={canvas}
      pending={pages.isFetching}
      error={!!pages.error}
      loadMore={
        pages.hasMore
          ? () => void pages.loadMore()
          : pages.error
            ? () => void pages.refresh()
            : undefined
      }
    />
  );
}

export interface FileMentionHandle {
  openPicker: () => void;
}

function caretOffset(root: HTMLElement) {
  const selection = window.getSelection();
  if (
    !selection?.rangeCount ||
    !selection.isCollapsed ||
    !selection.anchorNode ||
    !root.contains(selection.anchorNode)
  )
    return null;
  const before = selection.getRangeAt(0).cloneRange();
  before.selectNodeContents(root);
  before.setEnd(selection.anchorNode, selection.anchorOffset);
  return editorText(before.cloneContents()).length;
}

type Mention = NonNullable<ReturnType<typeof fileMentionQuery>> & {
  suffix?: string;
  skill?: boolean;
};

export function FileMentionInput({
  ref,
  describedBy,
  value,
  onChange,
  files,
  resources,
  sessionId,
  disabled,
  running,
  focusVersion,
  onPaste,
  onSubmit,
}: {
  ref?: Ref<FileMentionHandle>;
  describedBy?: string;
  value: string;
  onChange: (value: string) => void;
  files: DraftFile[];
  resources?: DraftResource[];
  sessionId?: string;
  disabled: boolean;
  running: boolean;
  focusVersion: number;
  onPaste: (event: ClipboardEvent<HTMLDivElement>) => void;
  onSubmit: () => void;
}) {
  const t = useMessages();

  const container = useRef<HTMLDivElement>(null);
  const editor = useRef<HTMLDivElement>(null);
  const picker = useRef<PickerHandle>(null);
  const composing = useRef(false);
  const [mention, setMention] = useState<Mention | null>(null);
  const [active, setActive] = useState<string>();
  const [chips, setChips] = useState<HTMLSpanElement[]>([]);
  const id = useId();
  const open = !!mention;
  useEffect(() => {
    if (!open) return;
    // Clicking a picker control can blur the editable before its click fires.
    // Only a click or focus change outside the whole picker dismisses it.
    function dismissOutside(event: Event) {
      if (event.target instanceof Element && event.target.closest("[data-hover-preview]")) return;
      if (event.target instanceof Node && !container.current?.contains(event.target))
        setMention(null);
    }
    document.addEventListener("click", dismissOutside, true);
    document.addEventListener("focusin", dismissOutside, true);
    return () => {
      document.removeEventListener("click", dismissOutside, true);
      document.removeEventListener("focusin", dismissOutside, true);
    };
  }, [open]);
  useLayoutEffect(() => {
    const root = editor.current;
    if (!root) return;
    if (editorText(root) !== value) renderDraft(root, value);
    // The browser owns the editable and its undo stack. Mount previews only
    // inside atomic tags, including those restored by native undo or paste.
    const next = Array.from(root.querySelectorAll<HTMLSpanElement>("[data-visual-mention]"));
    if (next.length !== chips.length || next.some((chip, index) => chip !== chips[index])) {
      for (const chip of next) if (!chips.includes(chip)) chip.replaceChildren();
      setChips(next);
    }
    if (!value) setMention(null);
  }, [value, chips]);
  useLayoutEffect(() => {
    if (focusVersion && editor.current) {
      editor.current.focus();
      setCaret(editor.current, editorText(editor.current).length);
    }
  }, [focusVersion]);
  useImperativeHandle(ref, () => ({
    openPicker() {
      const root = editor.current;
      if (!root || disabled || composing.current) return;
      if (mention) {
        setMention(null);
        return;
      }
      const text = editorText(root);
      const caret = caretOffset(root) ?? text.length;
      root.focus();
      setCaret(root, caret);
      // The toolbar opens a zero-length query. Dismissing it leaves the draft untouched.
      setMention(
        fileMentionQuery(text, caret) ?? {
          start: caret,
          end: caret,
          query: "",
          suffix: text.slice(caret),
        },
      );
    },
  }));
  function updateMention() {
    if (composing.current) return;
    const root = editor.current;
    const caret = root && caretOffset(root);
    if (!root || caret === null || disabled) {
      setMention(null);
      return;
    }
    const text = editorText(root);
    const skill = /(?:^|[ \t\r\n(])\$([\p{L}\p{M}\p{N}_-]*)$/u.exec(text.slice(0, caret));
    if (skill && !running) {
      setMention({ skill: true, query: skill[1], start: caret - skill[1].length - 1, end: caret });
      return;
    }
    const typed = fileMentionQuery(text, caret);
    if (
      !typed &&
      mention?.suffix !== undefined &&
      caret >= mention.start &&
      text.slice(caret) === mention.suffix
    ) {
      const query = text.slice(mention.start, caret);
      if (!query.includes("\n")) {
        setMention({ ...mention, query, end: caret });
        return;
      }
    }
    setMention(typed);
  }
  function insertText(text: string) {
    const root = editor.current;
    const selection = window.getSelection();
    if (!root || !selection?.rangeCount || !root.contains(selection.anchorNode)) return;
    const range = selection.getRangeAt(0);
    const fragment = document.createElement("div");
    renderDraft(fragment, text);
    const inserted = resourceMentions(text).length
      ? document.execCommand?.("insertHTML", false, fragment.innerHTML)
      : document.execCommand?.("insertText", false, text);
    if (inserted) {
      onChange(editorText(root));
      updateMention();
      return;
    }
    range.deleteContents();
    const last = fragment.lastChild;
    if (!last) return;
    const content = document.createDocumentFragment();
    content.append(...fragment.childNodes);
    range.insertNode(content);
    range.setStartAfter(last);
    range.collapse(true);
    selection.removeAllRanges();
    selection.addRange(range);
    onChange(editorText(root));
    updateMention();
  }
  function pick(resource: InputResource | string) {
    if (!mention || !editor.current) return;
    const text = editorText(editor.current);
    const directory =
      typeof resource !== "string" && resource.file?.type === "directory"
        ? resource.file
        : undefined;
    const separator =
      mention.suffix !== undefined && /\S$/.test(text.slice(0, mention.start)) ? " " : "";
    const token =
      typeof resource === "string"
        ? `$${resource} `
        : separator + (directory ? `@${fileUri(directory)}/` : `${resourceMention(resource)} `);
    const next = text.slice(0, mention.start) + token + text.slice(mention.end);
    editor.current.focus();
    const range = draftRange(editor.current, mention.start);
    const end = draftRange(editor.current, mention.end);
    range.setEnd(end.startContainer, end.startOffset);
    window.getSelection()?.removeAllRanges();
    window.getSelection()?.addRange(range);
    insertText(token);
    if (editorText(editor.current) !== next) {
      renderDraft(editor.current, next);
      setCaret(editor.current, mention.start + token.length);
    }
    setMention(directory ? fileMentionQuery(next, mention.start + token.length) : null);
    onChange(next);
  }
  const pickerProps = {
    id,
    query: mention?.query ?? "",
    sessionId,
    files,
    resources,
    onPick: pick,
    refocusEditor() {
      if (mention && editor.current && document.activeElement !== editor.current) {
        editor.current.focus({ preventScroll: true });
        setCaret(editor.current, mention.end);
      }
    },
    onActive: setActive,
    ref: picker,
  };
  return (
    <div ref={container} className="relative min-w-0">
      {chips.map((chip) => {
        const file = fileMentions(chip.dataset.fileMention ?? "")[0];
        return (
          file &&
          createPortal(
            <InlineFile sessionId={sessionId} reference={file.reference} draft>
              @{file.name}
            </InlineFile>,
            chip,
          )
        );
      })}
      {mention &&
        (mention.skill ? (
          <SkillOptions {...pickerProps} onPick={pick} />
        ) : sessionId ? (
          <SessionMentionOptions {...pickerProps} sessionId={sessionId} />
        ) : (
          <MentionOptions {...pickerProps} />
        ))}
      {/* biome-ignore lint/a11y/useSemanticElements: an editable textbox is required for atomic inline file tags */}
      <div
        ref={editor}
        role="textbox"
        aria-label={running ? t("chat.feedbackForCurrentTurn") : t("common.message")}
        aria-multiline="true"
        aria-describedby={describedBy}
        aria-disabled={disabled}
        aria-autocomplete="list"
        aria-controls={mention ? id : undefined}
        aria-activedescendant={mention ? active : undefined}
        contentEditable={!disabled}
        suppressContentEditableWarning
        tabIndex={disabled ? -1 : 0}
        data-placeholder={running ? t("chat.addACorrectionOrMoreContext") : t("chat.messageMorph")}
        className="max-h-[min(11.25rem,28dvh)] min-h-10 overflow-y-auto whitespace-pre-wrap break-words px-1.5 py-1.5 text-reading leading-6 caret-primary outline-none empty:before:pointer-events-none empty:before:text-muted-foreground empty:before:content-[attr(data-placeholder)]"
        onInput={() => {
          if (editor.current?.innerHTML === "<br>") editor.current.replaceChildren();
          if (editor.current) onChange(editorText(editor.current));
          updateMention();
        }}
        onClick={updateMention}
        onKeyUp={(event) => {
          if (event.key !== "Escape" && event.key !== "Enter" && event.key !== "Tab")
            updateMention();
        }}
        onCompositionStart={() => {
          composing.current = true;
          if (mention?.suffix === undefined) setMention(null);
        }}
        onCompositionEnd={() => {
          composing.current = false;
          if (editor.current) onChange(editorText(editor.current));
          updateMention();
        }}
        onPaste={(event) => {
          onPaste(event);
          if (disabled || event.defaultPrevented) return;
          const text = event.clipboardData.getData("text/plain");
          if (!text) return;
          event.preventDefault();
          insertText(text);
        }}
        onCopy={(event) => {
          const selection = window.getSelection();
          if (!selection?.rangeCount || !editor.current?.contains(selection.anchorNode)) return;
          const text = editorText(selection.getRangeAt(0).cloneContents());
          event.clipboardData.setData("text/plain", text);
          event.preventDefault();
        }}
        onKeyDown={(event) => {
          if (disabled || composing.current || event.nativeEvent.isComposing) return;
          if (mention && event.key === "Escape") {
            event.preventDefault();
            setMention(null);
            return;
          }
          if (mention && picker.current?.keyDown(event)) return;
          if (event.key === "Enter") {
            event.preventDefault();
            if (event.shiftKey) insertText("\n");
            else onSubmit();
          }
        }}
      />
    </div>
  );
}
