import { msg } from "@/i18n";
import { asRecord } from "./tool-output";

interface ExternalToolPresentation {
  label: string;
  icon: "search" | "web";
}

const exaTools: Record<string, ExternalToolPresentation> = {
  mcp_exa__web_search_exa: {
    get label() {
      return msg("common.searchTheWebExa");
    },
    icon: "search",
  },
  mcp_exa__web_fetch_exa: {
    get label() {
      return msg("common.readWebPagesExa");
    },
    icon: "web",
  },
};

export function externalToolPresentation(
  name: string,
  args?: unknown,
): ExternalToolPresentation | undefined {
  if (Object.hasOwn(exaTools, name)) return exaTools[name];
  if (name !== "deepseek_web") return undefined;
  const action = asRecord(args).action;
  if (action === "search") return { label: msg("common.searchTheWebDeepSeek"), icon: "search" };
  if (action === "fetch") return { label: msg("common.readWebPageDeepSeek"), icon: "web" };
  return { label: msg("common.browseTheWebDeepSeek"), icon: "web" };
}
