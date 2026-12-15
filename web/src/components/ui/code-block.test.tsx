import { fireEvent, render, screen, waitFor } from "@testing-library/react";
import { afterEach, expect, it, vi } from "vitest";
import { CODE_HIGHLIGHT_MAX_LENGTH } from "@/lib/code-language";
import { CodeBlock } from "./code-block";

afterEach(() => vi.unstubAllGlobals());

it("keeps long chat output collapsible while copying its entire content", async () => {
  const writeText = vi.fn().mockResolvedValue(undefined);
  vi.stubGlobal("navigator", { clipboard: { writeText } });
  const value = Array.from({ length: 80 }, (_, line) => `output line ${line + 1}`).join("\n");
  const view = render(<CodeBlock value={value} />);
  expect(view.container.querySelector("code")?.textContent).not.toContain("output line 80");
  fireEvent.click(screen.getByRole("button", { name: "Copy output" }));
  await waitFor(() => expect(writeText).toHaveBeenCalledWith(value));
  fireEvent.click(screen.getByRole("button", { name: "Show full output (80 lines)" }));
  expect(view.container.querySelector("code")?.textContent).toBe(value);
  fireEvent.click(screen.getByRole("button", { name: "Show less" }));
  expect(view.container.querySelector("code")?.textContent).not.toContain("output line 80");
});

it("highlights code as text nodes while preserving exact content and full-copy behavior", async () => {
  const writeText = vi.fn().mockResolvedValue(undefined);
  vi.stubGlobal("navigator", { clipboard: { writeText } });
  const value = 'const markup = "<img src=x onerror=alert(1)>";\r\n// 中文 🐶';
  const view = render(<CodeBlock label="TSX" language="tsx" value={value} />);
  await waitFor(() =>
    expect(view.container.querySelector(".syntax-keyword")?.textContent).toBe("const"),
  );
  expect(view.container.querySelector("code")?.textContent).toBe(value);
  expect(view.container.querySelector("img,script")).toBeNull();
  fireEvent.click(screen.getByRole("button", { name: "Copy tsx" }));
  await waitFor(() => expect(writeText).toHaveBeenCalledExactlyOnceWith(value));
});

it("updates streamed text immediately and replaces stale highlighting when language changes", async () => {
  const view = render(<CodeBlock language="js" value="const answer = 1;" />);
  await waitFor(() => expect(view.container.querySelector(".syntax-keyword")).not.toBeNull());
  const appended = "const answer = 1;\n// next";
  view.rerender(<CodeBlock language="js" value={appended} />);
  expect(view.container.querySelector("code")?.textContent).toBe(appended);
  expect(view.container.querySelector(".syntax-keyword")?.textContent).toBe("const");
  view.rerender(<CodeBlock language="python" value="return 2" />);
  expect(view.container.querySelector("code")?.textContent).toBe("return 2");
  await waitFor(() =>
    expect(view.container.querySelector(".syntax-keyword")?.textContent).toBe("return"),
  );
  view.rerender(<CodeBlock language="unknown" value="return 2" />);
  expect(view.container.querySelector(".syntax-keyword")).toBeNull();
  expect(view.container.querySelector("code")?.textContent).toBe("return 2");
});

it("highlights large source readers while keeping the complete text", async () => {
  const value = "const x = 1;\n".repeat(Math.ceil(CODE_HIGHLIGHT_MAX_LENGTH / 12));
  const view = render(<CodeBlock language="javascript" value={value} variant="document" fill />);
  expect(view.container.querySelector("code")?.textContent).toBe(value);
  await waitFor(() =>
    expect(view.container.querySelector(".syntax-keyword")?.textContent).toBe("const"),
  );
  expect(view.container.querySelector("code")?.textContent).toBe(value);
});

it("keeps highlighted output collapsible without truncating what Copy sends", async () => {
  const value = Array.from({ length: 30 }, (_, line) => `const value${line} = ${line};`).join("\n");
  const view = render(<CodeBlock language="js" value={value} />);
  await waitFor(() => expect(view.container.querySelector(".syntax-keyword")).not.toBeNull());
  expect(view.container.querySelector("code")?.textContent).not.toContain("value29");
  fireEvent.click(screen.getByRole("button", { name: "Show full output (30 lines)" }));
  expect(view.container.querySelector("code")?.textContent).toBe(value);
  await waitFor(() => expect(view.container.querySelectorAll(".syntax-keyword").length).toBe(30));
});
