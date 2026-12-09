import { FileText } from "lucide-react";
import {
  type ClipboardEvent,
  type KeyboardEvent,
  type Ref,
  useId,
  useImperativeHandle,
  useLayoutEffect,
  useRef,
  useState,
} from "react";
import { FileThumbnail } from "@/components/files/file-thumbnail";
import { useFilePages } from "@/hooks/use-file-pages";
import { fileMention, fileMentionQuery, fileMentions } from "@/lib/file-mentions";
import { fileKey, type ManagedFile } from "@/lib/files";
import type { DraftFile } from "@/lib/message-files";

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
  for (const mention of fileMentions(value)) {
    if (mention.start > offset)
      nodes.push(document.createTextNode(value.slice(offset, mention.start)));
    const chip = document.createElement("span");
    chip.setAttribute("contenteditable", "false");
    chip.dataset.fileMention = mention.raw;
    chip.className =
      "inline-block max-w-full truncate align-bottom rounded border border-primary/20 bg-primary/5 px-1 text-primary";
    chip.textContent = `@${mention.name}`;
    chip.title = `${mention.reference.root}/${mention.reference.path}`;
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
  onPick: (file: ManagedFile) => void;
  onActive: (id: string | undefined) => void;
  ref: Ref<PickerHandle>;
}

function MentionOptions({
  id,
  query,
  sessionId,
  files,
  onPick,
  onActive,
  ref,
  history = [],
  loadMore,
  pending = false,
  error = false,
}: PickerProps & {
  history?: ManagedFile[];
  loadMore?: () => void;
  pending?: boolean;
  error?: boolean;
}) {
  const [selected, setSelected] = useState(0);
  const candidates = new Map<string, { file: ManagedFile; attached: boolean }>();
  for (const { file } of files) candidates.set(fileKey(file), { file, attached: true });
  for (const file of history)
    if (!candidates.has(fileKey(file))) candidates.set(fileKey(file), { file, attached: false });
  const search = query.toLocaleLowerCase().trim();
  const matches = [...candidates.values()].filter(({ file }) =>
    `${file.name} ${file.path}`.toLocaleLowerCase().includes(search),
  );
  const options = matches.slice(0, 20);
  const active = Math.min(selected, Math.max(0, options.length - 1));
  // biome-ignore lint/correctness/useExhaustiveDependencies: reset the highlighted option when the search changes
  useLayoutEffect(() => setSelected(0), [query]);
  useLayoutEffect(() => {
    onActive(options.length ? `${id}-${active}` : undefined);
  }, [id, active, options.length, onActive]);
  useImperativeHandle(ref, () => ({
    keyDown(event) {
      if (event.key === "ArrowDown" || event.key === "ArrowUp") {
        event.preventDefault();
        setSelected(
          (active + (event.key === "ArrowDown" ? 1 : -1) + options.length) % (options.length || 1),
        );
        return true;
      }
      if (event.key === "Enter" || event.key === "Tab") {
        if (options[active]) {
          event.preventDefault();
          onPick(options[active].file);
        } else if (event.key === "Enter") event.preventDefault();
        return event.key === "Enter" || !!options[active];
      }
      return false;
    },
  }));
  useLayoutEffect(() => {
    document.getElementById(`${id}-${active}`)?.scrollIntoView?.({ block: "nearest" });
  }, [id, active]);
  return (
    <div className="absolute inset-x-0 bottom-full z-30 mb-2 overflow-hidden rounded-md border border-border bg-background shadow-md">
      <div
        id={id}
        role="listbox"
        aria-label="Mention a file"
        className="max-h-64 overflow-auto p-1"
      >
        {options.map(({ file, attached }, index) => (
          <div
            key={fileKey(file)}
            id={`${id}-${index}`}
            role="option"
            aria-selected={active === index}
            tabIndex={-1}
            className={`flex cursor-pointer items-center gap-2 rounded px-2 py-1.5 text-sm ${active === index ? "bg-muted" : "hover:bg-muted"}`}
            onMouseDown={(event) => event.preventDefault()}
            onClick={() => onPick(file)}
            onKeyDown={(event) => {
              if (event.key === "Enter") onPick(file);
            }}
          >
            {sessionId ? (
              <FileThumbnail sessionId={sessionId} file={file} />
            ) : (
              <FileText className="size-4 shrink-0" />
            )}
            <span className="min-w-0 flex-1">
              <span className="block truncate">{file.name}</span>
              <span className="block truncate text-xs text-muted-foreground">
                {attached ? "Attached · " : ""}
                {file.root}/{file.path}
              </span>
            </span>
          </div>
        ))}
        {!options.length && (
          <p role="status" className="px-2 py-3 text-xs text-muted-foreground">
            {pending
              ? "Loading conversation files…"
              : error
                ? "Could not load conversation files."
                : "No matching files."}
          </p>
        )}
      </div>
      {(loadMore || matches.length > options.length) && (
        <div className="border-t border-border px-3 py-2 text-xs text-muted-foreground">
          {matches.length > options.length && <p>Type more to narrow the results.</p>}
          {loadMore && (
            <button
              type="button"
              disabled={pending}
              className="text-primary disabled:opacity-50"
              onMouseDown={(event) => event.preventDefault()}
              onClick={loadMore}
            >
              {pending ? "Loading…" : "Load earlier files"}
            </button>
          )}
        </div>
      )}
    </div>
  );
}

function SessionMentionOptions(props: PickerProps & { sessionId: string }) {
  const pages = useFilePages(props.sessionId, "session", "workspace", "", true);
  return (
    <MentionOptions
      {...props}
      history={pages.entries}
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

export function FileMentionInput({
  value,
  onChange,
  files,
  sessionId,
  disabled,
  running,
  focusVersion,
  onPaste,
  onSubmit,
}: {
  value: string;
  onChange: (value: string) => void;
  files: DraftFile[];
  sessionId?: string;
  disabled: boolean;
  running: boolean;
  focusVersion: number;
  onPaste: (event: ClipboardEvent<HTMLDivElement>) => void;
  onSubmit: () => void;
}) {
  const editor = useRef<HTMLDivElement>(null);
  const picker = useRef<PickerHandle>(null);
  const composing = useRef(false);
  const [mention, setMention] = useState<ReturnType<typeof fileMentionQuery>>(null);
  const [active, setActive] = useState<string>();
  const id = useId();
  useLayoutEffect(() => {
    if (editor.current && editorText(editor.current) !== value) renderDraft(editor.current, value);
    if (!value) setMention(null);
  }, [value]);
  useLayoutEffect(() => {
    if (focusVersion && editor.current) {
      editor.current.focus();
      setCaret(editor.current, editorText(editor.current).length);
    }
  }, [focusVersion]);
  function updateMention() {
    const selection = window.getSelection();
    const root = editor.current;
    if (
      !root ||
      !selection?.rangeCount ||
      !selection.isCollapsed ||
      composing.current ||
      disabled ||
      !root.contains(selection.anchorNode)
    ) {
      setMention(null);
      return;
    }
    const before = selection.getRangeAt(0).cloneRange();
    before.selectNodeContents(root);
    before.setEnd(selection.anchorNode as Node, selection.anchorOffset);
    const caret = editorText(before.cloneContents()).length;
    setMention(fileMentionQuery(editorText(root), caret));
  }
  function insertText(text: string) {
    const root = editor.current;
    const selection = window.getSelection();
    if (!root || !selection?.rangeCount || !root.contains(selection.anchorNode)) return;
    const range = selection.getRangeAt(0);
    const fragment = document.createElement("div");
    renderDraft(fragment, text);
    const inserted = fileMentions(text).length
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
  function pick(file: ManagedFile) {
    if (!mention || !editor.current) return;
    const text = editorText(editor.current);
    const token = `${fileMention(file.name, file)} `;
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
    setMention(null);
    onChange(next);
  }
  const pickerProps = {
    id,
    query: mention?.query ?? "",
    sessionId,
    files,
    onPick: pick,
    onActive: setActive,
    ref: picker,
  };
  return (
    <div className="relative min-w-0 flex-1">
      {mention &&
        (sessionId ? (
          <SessionMentionOptions {...pickerProps} sessionId={sessionId} />
        ) : (
          <MentionOptions {...pickerProps} />
        ))}
      {/* biome-ignore lint/a11y/useSemanticElements: an editable textbox is required for atomic inline file tags */}
      <div
        ref={editor}
        role="textbox"
        aria-label={running ? "Feedback for current turn" : "Message"}
        aria-multiline="true"
        aria-disabled={disabled}
        aria-autocomplete="list"
        aria-controls={mention ? id : undefined}
        aria-activedescendant={mention ? active : undefined}
        contentEditable={!disabled}
        suppressContentEditableWarning
        tabIndex={disabled ? -1 : 0}
        data-placeholder={running ? "Add a correction or more context…" : "Message Morph…"}
        className="max-h-[180px] min-h-[38px] overflow-y-auto whitespace-pre-wrap break-words px-2 py-2 text-sm leading-6 outline-none empty:before:pointer-events-none empty:before:text-muted-foreground empty:before:content-[attr(data-placeholder)]"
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
        onBlur={() => setMention(null)}
        onCompositionStart={() => {
          composing.current = true;
          setMention(null);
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
