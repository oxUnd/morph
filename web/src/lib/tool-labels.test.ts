import { expect, it, vi } from "vitest";
import { toolDisplayName } from "./tool-labels";

it("keeps readable tool labels in English even when the browser language is Chinese", () => {
  const language = vi.spyOn(navigator, "language", "get").mockReturnValue("zh-CN");
  try {
    expect(toolDisplayName("spawn_agent")).toBe("Start agent");
    expect(toolDisplayName("exec")).toBe("Run command");
    expect(toolDisplayName("canvas_inspect")).toBe("Inspect canvas");
    expect(toolDisplayName("canvas_create")).toBe("Create canvas cards");
    expect(toolDisplayName("canvas_run")).toBe("Run card tasks");
    expect(toolDisplayName("canvas_cancel")).toBe("Cancel card task");
    expect(toolDisplayName("canvas_plan")).toBe("Preview card tasks");
    expect(toolDisplayName("canvas_result")).toBe("Save card result");
    expect(toolDisplayName("canvas_apply")).toBe("Apply canvas operations");
    expect(toolDisplayName("wait_agent")).toBe("Wait for agent updates");
  } finally {
    language.mockRestore();
  }
});

it("preserves unknown extension identifiers without guessing from prefixes or prototype properties", () => {
  for (const name of [
    "custom_search",
    "mcp__server__exec",
    "mcp_other__web_search_exa",
    "mcp_res_exa__web_fetch_exa",
    "constructor",
    "toString",
  ])
    expect(toolDisplayName(name)).toBe(name);
});

it("uses functional names for the mounted Exa search and fetch tools", () => {
  expect(toolDisplayName("mcp_exa__web_search_exa")).toBe("Search the web (Exa)");
  expect(toolDisplayName("mcp_exa__web_fetch_exa")).toBe("Read web pages (Exa)");
});

it("distinguishes DeepSeek search and fetch using the actual request action", () => {
  expect(toolDisplayName("deepseek_web", { action: "search" })).toBe("Search the web (DeepSeek)");
  expect(toolDisplayName("deepseek_web", JSON.stringify({ action: "fetch" }))).toBe(
    "Read web page (DeepSeek)",
  );
  expect(toolDisplayName("deepseek_web")).toBe("Browse the web (DeepSeek)");
});
