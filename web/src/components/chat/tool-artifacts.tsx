import { FileText } from "lucide-react";
import { FileLink } from "@/components/files/file-link";
import { useMessages } from "@/i18n";
import type { ArtifactItem } from "@/lib/tool-presentation";
import { shortId } from "@/lib/utils";

export function ToolArtifacts({
  items,
  tool,
  separate = false,
}: {
  items: ArtifactItem[];
  tool?: string;
  separate?: boolean;
}) {
  const t = useMessages();

  return (
    <ul
      aria-label={tool ? t("chat.generatedFiles", { 0: tool }) : t("chat.generatedFilesLabel")}
      className="ml-5 mt-1 flex min-w-0 flex-wrap gap-x-4 gap-y-1 border-l border-border py-1 pl-3 text-xs"
    >
      {items.map((item) => {
        const owner = tool || item.tool || item.artifact.generation?.tool;
        const call = item.toolCallId || item.artifact.generation?.tool_call_id;
        return (
          <li key={item.id} className="flex min-w-0 items-start gap-1.5">
            <FileText className="mt-0.5 size-3.5 shrink-0 text-muted-foreground" />
            {separate && (
              <span
                className="shrink-0 text-muted-foreground"
                title={call ? t("chat.toolCall", { 0: call }) : undefined}
              >
                {owner || t("chat.generatedFile")}
                {call ? ` #${shortId(call)}` : ""}:
              </span>
            )}
            <FileLink reference={{ path: "", artifact: item.artifact.id }}>
              {item.artifact.filename}
            </FileLink>
          </li>
        );
      })}
    </ul>
  );
}
