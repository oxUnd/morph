import { type ComponentPropsWithoutRef, type RefObject, useLayoutEffect, useRef } from "react";
import { Textarea } from "@/components/ui/textarea";
import { useMessages } from "@/i18n";
import { finishComposition, textChanges } from "@/lib/canvas-text";

type Props = Omit<
  ComponentPropsWithoutRef<typeof Textarea>,
  "onChange" | "value" | "defaultValue"
> & {
  inputRef: RefObject<HTMLTextAreaElement | null>;
  value: string;
  onText: (value: string) => void;
};

// Programmatic value changes otherwise move the caret to the very end. Keep
// the selected characters and the scroll position when a peer edits above us.
function update(input: HTMLTextAreaElement, value: string) {
  if (input.value === value) return;
  if (document.activeElement !== input) {
    input.value = value;
    return;
  }
  const changes = textChanges(input.value, value);
  const map = (position: number, right: boolean) => {
    let source = 0;
    let target = 0;
    for (const [op, part] of changes) {
      if (op === 1) {
        if (position === source && !right) return target;
        target += part.length;
        continue;
      }
      if (position < source + part.length) return target + (op === 0 ? position - source : 0);
      source += part.length;
      if (op === 0) target += part.length;
    }
    return target;
  };
  const { selectionStart, selectionEnd, selectionDirection, scrollLeft, scrollTop } = input;
  const start = map(selectionStart, true);
  const end = selectionStart === selectionEnd ? start : Math.max(start, map(selectionEnd, false));
  input.value = value;
  input.setSelectionRange(start, end, selectionDirection);
  input.scrollLeft = scrollLeft;
  input.scrollTop = scrollTop;
}

export function CanvasTextarea({ inputRef, value, onText, ...props }: Props) {
  const t = useMessages();

  const initial = useRef(value);
  const composing = useRef(false);
  const pending = useRef<string | null>(null);
  useLayoutEffect(() => {
    if (props.disabled) {
      composing.current = false;
      pending.current = null;
      inputRef.current?.setCustomValidity("");
    }
    if (inputRef.current && pending.current === null) update(inputRef.current, value);
  });
  function commit(input: HTMLTextAreaElement) {
    if (composing.current || props.disabled) return;
    let next = input.value;
    if (pending.current !== null) {
      try {
        next = finishComposition(pending.current, next, value);
      } catch {
        // Keep the preedit and its original base while the author shortens
        // an oversized merge. Never publish the stale local value directly.
        input.setCustomValidity(t("canvas.theCombinedTextIsTooLongShortenThe"));
        input.reportValidity();
        return;
      }
      input.setCustomValidity("");
      pending.current = null;
      update(input, next);
    }
    if (next !== value) onText(next);
  }
  return (
    <Textarea
      {...props}
      ref={inputRef}
      defaultValue={initial.current}
      onChange={(event) => commit(event.currentTarget)}
      onCompositionStart={(event) => {
        props.onCompositionStart?.(event);
        composing.current = true;
        pending.current ??= event.currentTarget.value;
      }}
      onCompositionEnd={(event) => {
        composing.current = false;
        commit(event.currentTarget);
      }}
    />
  );
}
