import { type ParseOptions, parse } from "sugar-high/core";
import * as c from "sugar-high/lang/c";
import * as cpp from "sugar-high/lang/cpp";
import * as css from "sugar-high/lang/css";
import * as diff from "sugar-high/lang/diff";
import * as go from "sugar-high/lang/go";
import * as html from "sugar-high/lang/html";
import * as javascript from "sugar-high/lang/javascript";
import * as json from "sugar-high/lang/json";
import * as lua from "sugar-high/lang/lua";
import * as markdown from "sugar-high/lang/markdown";
import * as python from "sugar-high/lang/python";
import * as rust from "sugar-high/lang/rust";
import * as shell from "sugar-high/lang/shell";
import * as sql from "sugar-high/lang/sql";
import * as toml from "sugar-high/lang/toml";
import * as typescript from "sugar-high/lang/typescript";
import * as yaml from "sugar-high/lang/yaml";
import { CODE_HIGHLIGHT_MAX_LENGTH, type CodeLanguage } from "./code-language";

const languages: Record<CodeLanguage, ParseOptions> = {
  c,
  cpp,
  css,
  diff,
  go,
  html: { tokenize: (code) => html.tokenize(code, undefined) },
  javascript: { tokenize: (code) => javascript.tokenize(code, undefined) },
  json,
  lua,
  markdown,
  python,
  rust,
  shell,
  sql,
  toml,
  typescript: { tokenize: (code) => typescript.tokenize(code, undefined) },
  yaml,
};

export interface CodeLine {
  start: number;
  annotations: readonly string[];
  tokens: { start: number; kind: string; text: string }[];
  ending: string;
}

export function highlightCode(value: string, language: CodeLanguage): CodeLine[] | null {
  if (value.length > CODE_HIGHLIGHT_MAX_LENGTH) return null;
  const parsed = parse(value, languages[language]);
  const endings = value.match(/\r?\n/g) ?? [];
  let offset = 0;
  let tokenCount = 0;
  const lines = parsed.lines.map((line, index) => {
    const start = offset;
    const tokens = line.tokens
      .filter((token) => token.value)
      .map((token) => {
        const tokenStart = offset;
        offset += token.value.length;
        tokenCount += 1;
        return { start: tokenStart, kind: token.type, text: token.value };
      });
    const ending = endings[index] ?? "";
    offset += ending.length;
    return { start, annotations: line.annotations, tokens, ending };
  });
  if (
    tokenCount > 10_000 ||
    lines.map((line) => line.tokens.map((token) => token.text).join("") + line.ending).join("") !==
      value
  )
    return null;
  return lines;
}
