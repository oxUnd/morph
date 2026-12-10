export type CodeLanguage =
  | "c"
  | "cpp"
  | "css"
  | "diff"
  | "go"
  | "html"
  | "javascript"
  | "json"
  | "lua"
  | "markdown"
  | "python"
  | "rust"
  | "shell"
  | "sql"
  | "toml"
  | "typescript"
  | "yaml";

export const CODE_HIGHLIGHT_MAX_LENGTH = 64_000;

const aliases: Record<string, CodeLanguage> = {
  c: "c",
  h: "c",
  cpp: "cpp",
  "c++": "cpp",
  cc: "cpp",
  cxx: "cpp",
  hpp: "cpp",
  hxx: "cpp",
  hh: "cpp",
  css: "css",
  diff: "diff",
  patch: "diff",
  go: "go",
  html: "html",
  htm: "html",
  xml: "html",
  svg: "html",
  javascript: "javascript",
  js: "javascript",
  jsx: "javascript",
  mjs: "javascript",
  cjs: "javascript",
  json: "json",
  jsonc: "json",
  jsonl: "json",
  lua: "lua",
  markdown: "markdown",
  md: "markdown",
  mdx: "markdown",
  python: "python",
  py: "python",
  pyw: "python",
  rust: "rust",
  rs: "rust",
  shell: "shell",
  sh: "shell",
  bash: "shell",
  zsh: "shell",
  bashrc: "shell",
  zshrc: "shell",
  sql: "sql",
  toml: "toml",
  typescript: "typescript",
  ts: "typescript",
  tsx: "typescript",
  mts: "typescript",
  cts: "typescript",
  yaml: "yaml",
  yml: "yaml",
};

export function codeLanguage(language?: string): CodeLanguage | undefined {
  const name = language
    ?.trim()
    .toLowerCase()
    .replace(/^language-/, "");
  return name && Object.hasOwn(aliases, name) ? aliases[name] : undefined;
}

export function fileCodeLanguage(name: string, mime: string): CodeLanguage | undefined {
  const extension = name.includes(".") ? name.slice(name.lastIndexOf(".") + 1) : "";
  const language = codeLanguage(extension);
  if (language) return language;
  if (mime === "application/json" || mime.endsWith("+json")) return "json";
  if (mime === "application/xml" || mime === "text/xml" || mime.endsWith("+xml")) return "html";
  return codeLanguage(mime.replace(/^(?:text|application)\/(?:x-)?/, ""));
}
