import { Fragment, useEffect, useMemo, useRef, useState } from "react";
import type { CodeLine } from "@/lib/code-highlight";
import { CODE_HIGHLIGHT_MAX_LENGTH, codeLanguage } from "@/lib/code-language";

type CodeProps = { value: string; language?: string };

export function HighlightedCode({
  value,
  language,
  documentMode,
}: CodeProps & { documentMode?: boolean }) {
  const normalized = codeLanguage(language);
  return (
    <code className="syntax-code" data-language={normalized}>
      {documentMode && normalized && value.length > sliceSize ? (
        <SourceDocument value={value} language={normalized} />
      ) : (
        <TokenText value={value} language={language} />
      )}
    </code>
  );
}

// Keep the full text searchable and selectable, but only mount tokens near the viewport.
const sliceSize = 6000;

function sourceSlices(value: string) {
  const slices = [];
  for (let start = 0; start < value.length; ) {
    let end = Math.min(start + sliceSize, value.length);
    if (end < value.length) {
      const chunk = value.slice(start, end);
      const paragraph = start + chunk.lastIndexOf("\n\n") + 2;
      const line = start + chunk.lastIndexOf("\n") + 1;
      if (paragraph > start + sliceSize / 2) end = paragraph;
      else if (line > start) end = line;
      else if (/[\r\uD800-\uDBFF]/.test(value[end - 1])) end--;
    }
    slices.push({ start, text: value.slice(start, end) });
    start = end;
  }
  return slices;
}

function SourceDocument({ value, language }: CodeProps) {
  const container = useRef<HTMLSpanElement>(null);
  const slices = useMemo(() => sourceSlices(value), [value]);
  const [visible, setVisible] = useState(() => new Set([0]));
  useEffect(() => {
    const parent = container.current;
    if (!parent || typeof IntersectionObserver === "undefined") return;
    const observer = new IntersectionObserver(
      (entries) => {
        setVisible((previous) => {
          const next = new Set(previous);
          for (const entry of entries) {
            const start = Number(entry.target.getAttribute("data-start"));
            if (entry.isIntersecting) next.add(start);
            else next.delete(start);
          }
          return next;
        });
      },
      { rootMargin: "500px 0px" },
    );
    for (let index = 0; index < slices.length; index++) observer.observe(parent.children[index]);
    return () => observer.disconnect();
  }, [slices]);
  return (
    <span ref={container}>
      {slices.map(({ start, text }) => (
        <span key={start} data-start={start}>
          {visible.has(start) ? <TokenText value={text} language={language} /> : text}
        </span>
      ))}
    </span>
  );
}

function TokenText({ value, language }: CodeProps) {
  const normalized = codeLanguage(language);
  const [highlighted, setHighlighted] = useState<{
    value: string;
    language: string;
    lines: CodeLine[];
  } | null>(null);
  useEffect(() => {
    if (!normalized || value.length > CODE_HIGHLIGHT_MAX_LENGTH) {
      setHighlighted(null);
      return;
    }
    let active = true;
    const timer = window.setTimeout(() => {
      void import("@/lib/code-highlight")
        .then(({ highlightCode }) => {
          if (!active) return;
          const lines = highlightCode(value, normalized);
          setHighlighted(lines ? { value, language: normalized, lines } : null);
        })
        .catch(() => {
          if (active) setHighlighted(null);
        });
    }, 80);
    return () => {
      active = false;
      window.clearTimeout(timer);
    };
  }, [value, normalized]);
  const current =
    normalized &&
    value.length <= CODE_HIGHLIGHT_MAX_LENGTH &&
    highlighted?.language === normalized &&
    value.startsWith(highlighted.value)
      ? highlighted
      : null;
  return (
    <>
      {current ? (
        <>
          {current.lines.map((line) => (
            <Fragment key={line.start}>
              <span
                className={line.annotations.map((annotation) => `syntax-${annotation}`).join(" ")}
              >
                {line.tokens.map((token) => (
                  <span key={token.start} className={`syntax-${token.kind}`}>
                    {token.text}
                  </span>
                ))}
              </span>
              {line.ending}
            </Fragment>
          ))}
          {value.slice(current.value.length)}
        </>
      ) : (
        value
      )}
    </>
  );
}
