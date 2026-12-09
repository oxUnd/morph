import { asRecord } from "./tool-output";

interface ExternalToolPresentation {
  label: string;
  icon: "search" | "web";
}

const exaTools: Record<string, ExternalToolPresentation> = {
  mcp_exa__web_search_exa: { label: "Search the web (Exa)", icon: "search" },
  mcp_exa__web_fetch_exa: { label: "Read web pages (Exa)", icon: "web" },
};

export function externalToolPresentation(
  name: string,
  args?: unknown,
): ExternalToolPresentation | undefined {
  if (Object.hasOwn(exaTools, name)) return exaTools[name];
  if (name !== "deepseek_web") return undefined;
  const action = asRecord(args).action;
  if (action === "search") return { label: "Search the web (DeepSeek)", icon: "search" };
  if (action === "fetch") return { label: "Read web page (DeepSeek)", icon: "web" };
  return { label: "Browse the web (DeepSeek)", icon: "web" };
}
