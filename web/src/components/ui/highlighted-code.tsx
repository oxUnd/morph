import { Fragment, useEffect, useState } from "react";
import type { CodeLine } from "@/lib/code-highlight";
import { CODE_HIGHLIGHT_MAX_LENGTH, codeLanguage } from "@/lib/code-language";

export function HighlightedCode({ value, language }: { value: string; language?: string }) {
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
    <code className="syntax-code" data-language={normalized}>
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
    </code>
  );
}
