import { describe, expect, it } from "vitest";
import { highlightCode } from "./code-highlight";
import { CODE_HIGHLIGHT_MAX_LENGTH, codeLanguage, fileCodeLanguage } from "./code-language";

describe("code highlighting", () => {
  it.each([
    ["C++", "cpp"],
    ["language-tsx", "typescript"],
    ["jsx", "javascript"],
    ["bash", "shell"],
    ["py", "python"],
    ["yml", "yaml"],
  ])("normalizes the %s code fence", (input, expected) => {
    expect(codeLanguage(input)).toBe(expected);
  });

  it.each(["text", "unknown", "constructor", "__proto__"])("leaves %s as plain text", (language) =>
    expect(codeLanguage(language)).toBeUndefined(),
  );

  it.each([
    ["main.c", "application/octet-stream", "c"],
    ["view.TSX", "text/plain", "typescript"],
    ["config", "application/json", "json"],
    ["main.rs", "application/octet-stream", "rust"],
    ["script", "text/x-python", "python"],
    ["console.log", "text/plain", undefined],
  ])("selects source language for %s", (name, mime, expected) => {
    expect(fileCodeLanguage(name, mime)).toBe(expected);
  });

  it("preserves CRLF, tabs, Unicode and multiline comment boundaries", () => {
    const value = '/* 注释 🐶\r\n * return 1; */\r\nreturn "<script>";\r\n\t';
    const lines = highlightCode(value, "c");
    expect(lines).not.toBeNull();
    expect(
      lines?.map((line) => line.tokens.map((token) => token.text).join("") + line.ending).join(""),
    ).toBe(value);
    expect(lines?.[1]?.tokens.find((token) => token.text.includes("return"))?.kind).toBe("comment");
    expect(lines?.[2]?.tokens.find((token) => token.text === "return")?.kind).toBe("keyword");
  });

  it("retains addition and deletion annotations for diff blocks", () => {
    const lines = highlightCode("@@ -1 +1 @@\n-old\n+new\n", "diff");
    expect(lines?.[0]?.annotations).toContain("diff-hunk");
    expect(lines?.[1]?.annotations).toContain("diff-remove");
    expect(lines?.[2]?.annotations).toContain("diff-add");
  });

  it("bounds source length and token count", () => {
    expect(highlightCode("x".repeat(CODE_HIGHLIGHT_MAX_LENGTH + 1), "javascript")).toBeNull();
    expect(highlightCode("a+".repeat(6000), "javascript")).toBeNull();
  });
});
