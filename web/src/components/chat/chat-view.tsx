import { useInfiniteQuery } from "@tanstack/react-query";
import { ArrowDown, Loader2, TriangleAlert } from "lucide-react";
import { memo, useMemo } from "react";
import { FilesButton } from "@/components/files/file-manager-provider";
import { Button } from "@/components/ui/button";
import { Skeleton } from "@/components/ui/skeleton";
import { useSessionStream } from "@/hooks/use-session-stream";
import { useTranscriptScroll } from "@/hooks/use-transcript-scroll";
import { api, errorMessage } from "@/lib/api";
import type { ActionRequest } from "@/lib/interactions";
import { activePlans, plansFromTranscript } from "@/lib/plan-state";
import { queryKeys } from "@/lib/query-keys";
import type { QuotedReply } from "@/lib/quoted-reply";
import type { PendingInteraction, StreamItem } from "@/lib/stream-reducer";
import { toolRows } from "@/lib/tool-presentation";
import { mergeTranscript } from "@/lib/transcript";
import { cn } from "@/lib/utils";
import { AgentMessage } from "./agent-message";
import { ApprovalCard } from "./approval-card";
import { ChatMessage } from "./chat-message";
import { Composer } from "./composer";
import { ConversationTitle } from "./conversation-title";
import { EmptyState } from "./empty-state";
import { PlanPanel } from "./plan-panel";
import { AskUserCard } from "./question-card";
import { ReasoningBlock } from "./reasoning-block";
import { ToolArtifacts } from "./tool-artifacts";
import { ToolCallCard } from "./tool-call-card";
import { WorkingIndicator } from "./working-indicator";

function StreamItemView({
  item,
  onInspect,
  sessionId,
  responseId,
  onQuote,
  working,
}: {
  item: Exclude<StreamItem, { kind: "tool" }>;
  onInspect: () => void;
  sessionId?: string;
  responseId?: string;
  onQuote?: (quote: QuotedReply) => void;
  working?: boolean;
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

const Transcript = memo(function Transcript({
  items,
  turnId,
  working,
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
  onInspect: () => void;
  sessionId: string;
  onQuote: (quote: QuotedReply) => void;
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
        sessionId={sessionId}
        responseId={item.kind === "final" ? (item.feedbackId ?? item.id) : undefined}
        onQuote={onQuote}
        working={working && item.turnId === turnId}
      />
    );
  });
});

function PendingInteractionView({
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

export function ChatView({ sessionId, title }: { sessionId: string; title: string }) {
  const {
    state,
    draft,
    files,
    quote,
    quoteReply,
    removeQuote,
    uploading,
    uploadFiles,
    focusVersion,
    removeFile,
    setDraft,
    sending,
    stopping,
    stop,
    sendPrompt,
    respond,
    actionBusy,
    actionError,
    clearActionError,
  } = useSessionStream(sessionId);
  const messagesQuery = useInfiniteQuery({
    queryKey: queryKeys.messages(sessionId),
    initialPageParam: 0,
    queryFn: ({ pageParam }) => api.listMessages(sessionId, 100, pageParam || undefined),
    getNextPageParam: (page) =>
      page.has_more && page.next_before_sequence ? page.next_before_sequence : undefined,
    refetchOnMount: "always",
    staleTime: 2000,
  });
  const items = useMemo(
    () =>
      mergeTranscript(messagesQuery.data?.pages.flatMap((page) => page.items) ?? [], state.items),
    [messagesQuery.data?.pages, state.items],
  );
  const pendingFeedback = items.filter(
    (item): item is Extract<StreamItem, { kind: "user" }> =>
      item.kind === "user" && !!item.feedback && !!item.delivery && item.delivery !== "delivered",
  );
  const transcript = items.filter((item) => !pendingFeedback.some((feedback) => feedback === item));
  const plan = useMemo(
    () => activePlans(state.plan ?? plansFromTranscript(items)),
    [state.plan, items],
  );
  const { viewportRef, contentRef, showLatest, onScroll, pause, jumpToLatest } =
    useTranscriptScroll();
  const running = !!state.turnId;
  const waiting = state.pending.length > 0;
  const phase = stopping
    ? "Stopping…"
    : waiting
      ? "Waiting for you"
      : running
        ? "Working"
        : sending
          ? "Starting…"
          : "";
  const connected = state.connection === "live";
  const connection = connected
    ? "Connected"
    : state.connection === "connecting"
      ? "Connecting…"
      : state.connection === "reconnecting"
        ? "Reconnecting…"
        : "Offline";
  return (
    <div className="flex h-full min-h-0 flex-col">
      <header className="flex min-h-[60px] shrink-0 items-center gap-3 border-b border-border px-5 sm:px-8">
        <ConversationTitle key={sessionId} sessionId={sessionId} title={title} />
        {phase && (
          <span
            role="status"
            className={cn(
              "flex shrink-0 items-center gap-1.5 text-xs",
              waiting ? "text-warning" : "text-primary",
            )}
          >
            {phase === "Working" ? (
              <WorkingIndicator />
            ) : (
              <>
                {!waiting && <Loader2 className="size-3 animate-spin" />}
                {phase}
              </>
            )}
          </span>
        )}
        <span
          role="status"
          aria-label={`Event connection: ${connection}`}
          className="flex shrink-0 items-center gap-1.5 text-[11px] text-muted-foreground"
          title="Event connection"
        >
          {connected ? (
            <span className="size-1.5 rounded-full bg-success" aria-hidden="true" />
          ) : (
            <TriangleAlert className="size-3 text-warning" aria-hidden="true" />
          )}
          <span className="hidden sm:inline">{connection}</span>
        </span>
        <FilesButton />
      </header>
      <div className="relative min-h-0 flex-1">
        <div
          ref={viewportRef}
          className="h-full overflow-y-auto overscroll-contain"
          onScroll={onScroll}
        >
          <div
            ref={contentRef}
            className="mx-auto flex w-full max-w-[1040px] flex-col gap-4 px-5 py-6 sm:px-10"
          >
            {messagesQuery.hasNextPage && (
              <Button
                variant="ghost"
                size="sm"
                className="self-center"
                disabled={messagesQuery.isFetchingNextPage}
                onClick={() => {
                  pause();
                  void messagesQuery.fetchNextPage();
                }}
              >
                {messagesQuery.isFetchingNextPage
                  ? "Loading earlier messages…"
                  : "Load earlier messages"}
              </Button>
            )}
            {messagesQuery.isError && (
              <div role="alert" className="flex items-center gap-2 text-xs text-destructive">
                <span className="flex-1">
                  Could not load history: {errorMessage(messagesQuery.error)}
                </span>
                <Button variant="ghost" size="sm" onClick={() => void messagesQuery.refetch()}>
                  Retry
                </Button>
              </div>
            )}
            {messagesQuery.isPending && !items.length && (
              <div role="status" aria-label="Loading conversation" className="space-y-3">
                <Skeleton className="h-4 w-48" />
                <Skeleton className="h-4 w-3/4" />
              </div>
            )}
            {!messagesQuery.isPending && !items.length && <EmptyState onPick={setDraft} />}
            <Transcript
              items={transcript}
              turnId={state.turnId}
              working={phase === "Working"}
              onInspect={pause}
              sessionId={sessionId}
              onQuote={quoteReply}
              pending={state.pending}
              actionBusy={actionBusy}
              respond={respond}
            />
            {state.pending
              .filter(
                (entry) =>
                  !items.some((item) => item.kind === "interaction" && item.id === entry.id),
              )
              .map((interaction) => (
                <PendingInteractionView
                  key={interaction.id}
                  interaction={interaction}
                  busy={actionBusy === interaction.id}
                  onSubmit={(action) => respond(interaction.id, action)}
                />
              ))}
            {(running || sending) && (
              <div role="status" className="flex items-center gap-2 text-xs text-muted-foreground">
                {phase === "Working" ? (
                  <WorkingIndicator />
                ) : (
                  <>
                    {!waiting && <Loader2 className="size-3.5 animate-spin" />}
                    {phase}
                  </>
                )}
              </div>
            )}
          </div>
        </div>
        {plan?.plans.length || showLatest ? (
          <div
            className={cn(
              "pointer-events-none absolute inset-x-0 z-20 mx-auto flex w-full max-w-[1040px] flex-col items-end gap-2 px-5 sm:px-10",
              plan?.plans.length ? "bottom-0" : "bottom-3",
            )}
          >
            {showLatest && (
              <div className="flex w-full justify-center">
                <Button
                  variant="outline"
                  size="sm"
                  className="pointer-events-auto bg-background"
                  onClick={jumpToLatest}
                >
                  <ArrowDown />
                  Latest messages
                </Button>
              </div>
            )}
            {plan?.plans.length ? <PlanPanel key={sessionId} state={plan} /> : null}
          </div>
        ) : null}
      </div>
      <div className="mx-auto w-full max-w-[1040px] shrink-0 px-5 pb-5 pt-2 sm:px-10">
        {pendingFeedback.length > 0 && (
          <section
            aria-label="Pending feedback"
            className="mb-3 max-h-48 space-y-2 overflow-y-auto"
          >
            {pendingFeedback.map((item) => (
              <StreamItemView key={item.id} item={item} onInspect={pause} />
            ))}
          </section>
        )}
        {actionError && (
          <div
            role="alert"
            className="mb-3 flex items-center gap-2 rounded border border-destructive/25 bg-destructive/5 px-3 py-2 text-xs text-destructive"
          >
            <TriangleAlert className="size-4 shrink-0" />
            <span className="min-w-0 flex-1">{actionError}</span>
            <Button variant="ghost" size="sm" onClick={clearActionError}>
              Dismiss
            </Button>
          </div>
        )}
        <Composer
          key={sessionId}
          value={draft}
          files={files}
          quote={quote}
          onRemoveQuote={removeQuote}
          focusVersion={focusVersion}
          onRemoveFile={removeFile}
          uploading={uploading > 0}
          onUpload={uploadFiles}
          onChange={setDraft}
          running={running}
          sending={sending}
          stopping={stopping}
          disabled={state.connection !== "live" && !running}
          onSend={async (text) => {
            jumpToLatest();
            await sendPrompt(text);
          }}
          onStop={stop}
        />
      </div>
    </div>
  );
}
