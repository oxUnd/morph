import { TriangleAlert } from "lucide-react";
import { memo } from "react";
import type { ActionRequest } from "@/lib/interactions";
import type { QuotedReply } from "@/lib/quoted-reply";
import type { PendingInteraction, StreamItem } from "@/lib/stream-reducer";
import { toolRows } from "@/lib/tool-presentation";
import { AgentMessage } from "./agent-message";
import { ApprovalCard } from "./approval-card";
import { ChatMessage } from "./chat-message";
import { PlanPanel } from "./plan-panel";
import { AskUserCard } from "./question-card";
import { ReasoningBlock } from "./reasoning-block";
import { ToolArtifacts } from "./tool-artifacts";
import { ToolCallCard } from "./tool-call-card";

export function StreamItemView({
  item,
  onInspect,
  sessionId,
  responseId,
  onQuote,
  working,
  inputLabel,
  assistantLabel,
}: {
  item: Exclude<StreamItem, { kind: "tool" }>;
  onInspect: () => void;
  sessionId?: string;
  responseId?: string;
  onQuote?: (quote: QuotedReply) => void;
  working?: boolean;
  inputLabel?: string;
  assistantLabel?: string;
}) {
  switch (item.kind) {
    case "plan":
      return (
        <PlanPanel
          state={{
            plans: [item.plan],
            selectedPlanId: item.plan.id,
            explanation: item.explanation,
          }}
          presentation="feed"
          defaultOpen={false}
          onInspect={onInspect}
        />
      );
    case "agent_message":
      return <AgentMessage item={item} />;
    case "user":
      return (
        <ChatMessage
          content={item.text}
          author="user"
          label={inputLabel}
          delivery={item.delivery}
          feedback={item.feedback}
        />
      );
    case "reasoning":
      return (
        <ReasoningBlock
          source={item.source}
          streaming={item.open && working !== false}
          text={item.text}
          onInspect={onInspect}
        />
      );
    case "final":
      return (
        <ChatMessage
          content={item.text}
          author="assistant"
          label={assistantLabel}
          sessionId={sessionId}
          responseId={responseId}
          feedbackId={item.feedbackId}
          feedbackRating={item.feedbackRating}
          onQuote={onQuote}
        />
      );
    case "reflection":
      return (
        <p className="whitespace-pre-wrap break-words text-xs leading-6 text-muted-foreground">
          {item.text}
        </p>
      );
    case "artifact":
      return <ToolArtifacts items={[item]} separate />;
    case "interaction":
      return <p className="text-xs text-muted-foreground">{item.label}</p>;
    case "error":
      if (item.stopped)
        return (
          <p role="status" className="text-xs text-muted-foreground">
            {item.message}
          </p>
        );
      return (
        <div
          role="alert"
          className="flex items-start gap-2 rounded border border-destructive/25 bg-destructive/5 p-3 text-xs text-destructive"
        >
          <TriangleAlert className="size-4 shrink-0" />
          <span>{item.message}</span>
        </div>
      );
  }
}

export const Transcript = memo(function Transcript({
  items,
  turnId,
  working,
  inputLabel,
  assistantLabel,
  onInspect,
  sessionId,
  onQuote,
  pending,
  actionBusy,
  respond,
}: {
  items: StreamItem[];
  pending: PendingInteraction[];
  actionBusy: string | null;
  respond: (id: string, action: ActionRequest) => Promise<void>;
  turnId: string | null;
  working: boolean;
  inputLabel?: string;
  assistantLabel?: string;
  onInspect: () => void;
  sessionId: string;
  onQuote?: (quote: QuotedReply) => void;
}) {
  return toolRows(items).map((item) => {
    if (item.kind === "tool_run") {
      return <ToolCallCard key={item.id} run={item} onInspect={onInspect} />;
    }
    const interaction =
      item.kind === "interaction" ? pending.find((entry) => entry.id === item.id) : undefined;
    if (interaction)
      return (
        <PendingInteractionView
          key={item.id}
          interaction={interaction}
          busy={actionBusy === item.id}
          onSubmit={(action) => respond(item.id, action)}
        />
      );
    return (
      <StreamItemView
        key={item.id}
        item={item}
        onInspect={onInspect}
        inputLabel={inputLabel}
        assistantLabel={assistantLabel}
        sessionId={sessionId}
        responseId={item.kind === "final" ? (item.feedbackId ?? item.id) : undefined}
        onQuote={onQuote}
        working={working && item.turnId === turnId}
      />
    );
  });
});

export function PendingInteractionView({
  interaction,
  busy,
  onSubmit,
}: {
  interaction: PendingInteraction;
  busy: boolean;
  onSubmit: (action: ActionRequest) => Promise<void>;
}) {
  return interaction.kind === "ask_user" ? (
    <AskUserCard busy={busy} interaction={interaction} onSubmit={onSubmit} />
  ) : (
    <ApprovalCard busy={busy} interaction={interaction} onSubmit={onSubmit} />
  );
}
