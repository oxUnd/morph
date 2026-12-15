import { ChevronRight, Users } from "lucide-react";
import { Markdown } from "@/components/markdown";
import { CodeBlock } from "@/components/ui/code-block";
import type { AgentMailItem } from "@/lib/agent-mail";

const labels: Record<string, string> = {
  FINAL_ANSWER: "Final report",
  MESSAGE: "Message",
  NEW_TASK: "Task",
  BUDGET_REMINDER: "Budget reminder",
  FINISH_REQUEST: "Finish request",
};

export function AgentMessage({ item }: { item: AgentMailItem }) {
  const sender = item.sender?.replace(/^\/root\//, "") || "Agent";
  const preview =
    item.body
      .trim()
      .split("\n")
      .find((line) => line.trim()) ?? "";
  return (
    <details
      className="group/agent min-w-0 rounded-md bg-muted/50 px-3 py-2"
      aria-label={`Agent message from ${sender}`}
    >
      <summary className="flex cursor-pointer list-none items-start gap-2 rounded text-xs outline-none focus-visible:ring-2 focus-visible:ring-ring [&::-webkit-details-marker]:hidden">
        <Users className="mt-0.5 size-4 shrink-0 text-muted-foreground" />
        <span className="min-w-0 flex-1">
          <span className="flex flex-wrap items-center gap-x-2 gap-y-1">
            <span className="font-medium">{sender}</span>
            <span className="text-muted-foreground">
              {labels[item.messageType] ?? item.messageType}
            </span>
          </span>
          <span className="mt-1 block truncate leading-5 text-muted-foreground">
            {preview || "Agent coordination update"}
          </span>
        </span>
        <ChevronRight className="mt-0.5 size-3.5 shrink-0 text-muted-foreground group-open/agent:rotate-90" />
      </summary>
      <div className="min-w-0 pt-3">
        <p className="mb-3 break-words text-caption text-muted-foreground">
          From {item.sender ?? "agent"}
          {item.recipient ? ` · To ${item.recipient}` : ""}
        </p>
        <Markdown content={item.body} />
        <details className="mt-3 text-caption text-muted-foreground">
          <summary className="cursor-pointer rounded py-1">Original message</summary>
          <CodeBlock label="Original message" value={item.text} />
        </details>
      </div>
    </details>
  );
}
