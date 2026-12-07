import { useInfiniteQuery } from "@tanstack/react-query";
import { ArrowDown, ChevronRight, Loader2, TriangleAlert } from "lucide-react";
import { memo, useEffect, useMemo, useState } from "react";
import { FileLink } from "@/components/files/file-link";
import { FilesButton } from "@/components/files/file-manager-provider";
import { Button } from "@/components/ui/button";
import { Skeleton } from "@/components/ui/skeleton";
import { useSessionStream } from "@/hooks/use-session-stream";
import { useTranscriptScroll } from "@/hooks/use-transcript-scroll";
import { api, errorMessage } from "@/lib/api";
import type { ActionRequest } from "@/lib/interactions";
import { queryKeys } from "@/lib/query-keys";
import type { QuotedReply } from "@/lib/quoted-reply";
import type { PendingInteraction, StreamItem } from "@/lib/stream-reducer";
import { mergeTranscript } from "@/lib/transcript";
import { cn } from "@/lib/utils";
import { AgentMessage } from "./agent-message";
import { ApprovalCard } from "./approval-card";
import { ChatMessage } from "./chat-message";
import { Composer } from "./composer";
import { ConversationTitle } from "./conversation-title";
import { EmptyState } from "./empty-state";
import { AskUserCard } from "./question-card";
import { ReasoningBlock } from "./reasoning-block";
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
  item: StreamItem;
  onInspect: () => void;
  sessionId?: string;
  responseId?: string;
  onQuote?: (quote: QuotedReply) => void;
  working?: boolean;
}) {
  switch (item.kind) {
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
    case "tool":
      return <ToolCallCard item={item} onInspect={onInspect} />;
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
      return (
        <div className="py-1 text-xs text-muted-foreground">
          <FileLink reference={{ path: "", artifact: item.artifact.id }}>
            {item.artifact.filename}
          </FileLink>
        </div>
      );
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

const isProcess = (item: StreamItem) => ["tool", "reasoning", "reflection"].includes(item.kind);

function Process({
  items,
  active,
  working,
  onInspect,
}: {
  items: StreamItem[];
  active: boolean;
  working: boolean;
  onInspect: () => void;
}) {
  const hasError = items.some((item) => item.kind === "tool" && item.status === "error");
  const [open, setOpen] = useState(active || hasError);
  const [inspecting, setInspecting] = useState(false);
  useEffect(() => {
    if (!inspecting) setOpen(active || hasError);
  }, [active, hasError, inspecting]);
  const inspect = () => {
    setInspecting(true);
    onInspect();
  };
  const tools = items.filter((item) => item.kind === "tool");
  return (
    <section className="min-w-0" aria-label="Execution process">
      <button
        type="button"
        aria-expanded={open}
        className="flex w-full items-center gap-2 rounded py-1 text-left text-xs text-muted-foreground hover:text-foreground focus-visible:outline-2 focus-visible:outline-ring"
        onClick={() => {
          inspect();
          setOpen(!open);
        }}
      >
        {working ? (
          <WorkingIndicator />
        ) : (
          <ChevronRight className={cn("size-3.5", open && "rotate-90")} />
        )}
        {!working && <span>Execution details</span>}
        {tools.length > 0 && (
          <span className="ml-auto text-[11px] tabular-nums">
            {tools.length} {tools.length === 1 ? "tool" : "tools"}
          </span>
        )}
      </button>
      {open && (
        <div className="mt-1 space-y-1 pl-5">
          {items.map((item) => (
            <StreamItemView key={item.id} item={item} onInspect={inspect} working={working} />
          ))}
        </div>
      )}
    </section>
  );
}

const Transcript = memo(function Transcript({
  items,
  turnId,
  working,
  onInspect,
  sessionId,
  onQuote,
}: {
  items: StreamItem[];
  turnId: string | null;
  working: boolean;
  onInspect: () => void;
  sessionId: string;
  onQuote: (quote: QuotedReply) => void;
}) {
  const blocks: { id: string; items: StreamItem[]; process: boolean; responseId?: string }[] = [];
  const responseCounts = new Map<string, number>();
  for (const item of items) {
    if (isProcess(item) || item.kind === "artifact") {
      let process = blocks.at(-1);
      if (!process?.process || process.items[0]?.turnId !== item.turnId) {
        process = { id: item.id, items: [], process: true };
        blocks.push(process);
      }
      process.items.push(item);
      continue;
    }
    const responseIndex = responseCounts.get(item.turnId ?? "") ?? 0;
    if (item.kind === "final") responseCounts.set(item.turnId, responseIndex + 1);
    blocks.push({
      id: item.id,
      items: [item],
      process: false,
      responseId: item.kind === "final" ? `${item.turnId || item.id}:${responseIndex}` : undefined,
    });
  }
  return blocks.map((block) =>
    block.process ? (
      <Process
        key={block.id}
        items={block.items}
        active={!!turnId && block.items[0]?.turnId === turnId && block === blocks.at(-1)}
        working={
          working && !!turnId && block.items[0]?.turnId === turnId && block === blocks.at(-1)
        }
        onInspect={onInspect}
      />
    ) : (
      <StreamItemView
        key={`message:${block.id}`}
        item={block.items[0] as StreamItem}
        onInspect={onInspect}
        sessionId={sessionId}
        responseId={block.responseId}
        onQuote={onQuote}
      />
    ),
  );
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
    (item) =>
      item.kind === "user" && item.feedback && item.delivery && item.delivery !== "delivered",
  );
  const transcript = items.filter((item) => !pendingFeedback.includes(item));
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
            />
            {state.pending.map((interaction) => (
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
        {showLatest && (
          <div className="pointer-events-none absolute inset-x-0 bottom-3 flex justify-center">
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
