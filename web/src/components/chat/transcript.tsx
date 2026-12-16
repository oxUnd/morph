import { TriangleAlert } from "lucide-react";
import { memo } from "react";
import { Markdown } from "@/components/markdown";
import { Notice } from "@/components/ui/notice";
import { type ActionRequest, interactionLabel } from "@/lib/interactions";
import { processRows } from "@/lib/process-presentation";
import type { QuotedReply } from "@/lib/quoted-reply";
import type { PendingInteraction, StreamItem } from "@/lib/stream-reducer";
import { AgentMessage } from "./agent-message";
import { ApprovalCard } from "./approval-card";
import { ChatMessage } from "./chat-message";
import { ExecutionProcess } from "./execution-process";
import { AskUserCard } from "./question-card";
import { ReasoningBlock } from "./reasoning-block";
import { ToolArtifacts } from "./tool-artifacts";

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
      return null;
    case "agent_message":
      return <AgentMessage item={item} />;
    case "user":
      return (
        <ChatMessage
          content={item.text}
          author="user"
          questions={item.questions}
          assignmentDetails={item.assignmentDetails}
          sessionId={sessionId}
          label={inputLabel}
          delivery={item.delivery}
          feedback={item.feedback}
        />
      );
    case "reasoning":
      if (item.source === "thought" && !item.callAnchor)
        return <ChatMessage content={item.text} author="assistant" label={assistantLabel} />;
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
        <ReasoningBlock
          source="reflection"
          streaming={false}
          text={item.text}
          onInspect={onInspect}
        />
      );
    case "artifact":
      return <ToolArtifacts items={[item]} separate />;
    case "interaction":
      return <Markdown className="interaction-markdown" content={interactionLabel(item.label)} />;
    case "error":
      if (item.stopped)
        return (
          <p role="status" className="text-xs text-muted-foreground">
            {item.message}
          </p>
        );
      return (
        <Notice className="flex items-start gap-2">
          <TriangleAlert className="size-4 shrink-0" />
          <span>{item.message}</span>
        </Notice>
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
  const renderRecord = (item: Exclude<StreamItem, { kind: "tool" }>) => {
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
  };
  const rows = processRows(items, working ? turnId : null);
  const activeProcessId = rows
    .filter((row) => row.kind === "process" && row.turnId === turnId)
    .at(-1)?.id;
  return rows.map((item) =>
    item.kind === "process" ? (
      <ExecutionProcess
        key={item.id}
        group={item}
        working={working && item.id === activeProcessId}
        onInspect={onInspect}
        renderRecord={renderRecord}
      />
    ) : (
      renderRecord(item)
    ),
  );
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
