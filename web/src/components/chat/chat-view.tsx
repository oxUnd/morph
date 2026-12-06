import { useQuery } from "@tanstack/react-query";
import { ArrowDown, ChevronRight, Loader2, TriangleAlert } from "lucide-react";
import { memo, useEffect, useMemo, useState } from "react";
import { FilesButton } from "@/components/files/file-manager-provider";
import { Button } from "@/components/ui/button";
import { Skeleton } from "@/components/ui/skeleton";
import { useSessionStream } from "@/hooks/use-session-stream";
import { useTranscriptScroll } from "@/hooks/use-transcript-scroll";
import { api, errorMessage } from "@/lib/api";
import type { ActionRequest } from "@/lib/interactions";
import { queryKeys } from "@/lib/query-keys";
import type { PendingInteraction, StreamItem } from "@/lib/stream-reducer";
import { mergeTranscript } from "@/lib/transcript";
import { cn } from "@/lib/utils";
import { AgentMessage } from "./agent-message";
import { ApprovalCard } from "./approval-card";
import { ArtifactCard } from "./artifact-card";
import { ChatMessage } from "./chat-message";
import { Composer } from "./composer";
import { EmptyState } from "./empty-state";
import { AskUserCard } from "./question-card";
import { ReasoningBlock } from "./reasoning-block";
import { ToolCallCard } from "./tool-call-card";

function StreamItemView({ item, onInspect }: { item: StreamItem; onInspect: () => void }) {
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
          streaming={item.open}
          text={item.text}
          onInspect={onInspect}
        />
      );
    case "tool":
      return <ToolCallCard item={item} onInspect={onInspect} />;
    case "final":
      return <ChatMessage content={item.text} author="assistant" />;
    case "reflection":
      return (
        <p className="whitespace-pre-wrap break-words text-xs leading-6 text-muted-foreground">
          {item.text}
        </p>
      );
    case "artifact":
      return <ArtifactCard artifact={item.artifact} />;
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
  onInspect,
}: {
  items: StreamItem[];
  active: boolean;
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
  const done = tools.filter((item) => item.kind === "tool" && item.status === "done").length;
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
        {active ? (
          <Loader2 className="size-3.5 animate-spin text-primary" />
        ) : (
          <ChevronRight className={cn("size-3.5", open && "rotate-90")} />
        )}
        <span>{active ? "In progress" : "Execution details"}</span>
        {tools.length > 0 && (
          <span className="ml-auto text-[11px] tabular-nums">
            {done} of {tools.length} tools completed
          </span>
        )}
      </button>
      {open && (
        <div className="mt-1 space-y-1 pl-5">
          {items.map((item) => (
            <StreamItemView key={item.id} item={item} onInspect={inspect} />
          ))}
        </div>
      )}
    </section>
  );
}

const Transcript = memo(function Transcript({
  items,
  turnId,
  onInspect,
}: {
  items: StreamItem[];
  turnId: string | null;
  onInspect: () => void;
}) {
  const blocks: { id: string; items: StreamItem[]; process: boolean }[] = [];
  for (const item of items) {
    const previous = blocks.at(-1);
    if (isProcess(item) && previous?.process && previous.items[0]?.turnId === item.turnId)
      previous.items.push(item);
    else blocks.push({ id: item.id, items: [item], process: isProcess(item) });
  }
  return blocks.map((block) =>
    block.process ? (
      <Process
        key={block.id}
        items={block.items}
        active={!!turnId && block.items[0]?.turnId === turnId}
        onInspect={onInspect}
      />
    ) : (
      <StreamItemView key={block.id} item={block.items[0] as StreamItem} onInspect={onInspect} />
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
  const messagesQuery = useQuery({
    queryKey: queryKeys.messages(sessionId),
    queryFn: () => api.listMessages(sessionId),
    refetchOnMount: "always",
    staleTime: 2000,
  });
  const items = useMemo(
    () => mergeTranscript(messagesQuery.data?.items ?? [], state.items),
    [messagesQuery.data?.items, state.items],
  );
  const { viewportRef, contentRef, following, onScroll, pause, jumpToLatest } =
    useTranscriptScroll();
  const running = !!state.turnId;
  const waiting = state.pending.length > 0;
  const phase = stopping
    ? "Stopping…"
    : waiting
      ? "Waiting for you"
      : running
        ? state.phase === "thinking"
          ? "Thinking"
          : "Working"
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
        <h1 className="min-w-0 flex-1 truncate text-sm font-medium" title={title}>
          {title || "Conversation"}
        </h1>
        {phase && (
          <span
            role="status"
            className={cn(
              "flex shrink-0 items-center gap-1.5 text-xs",
              waiting ? "text-amber-700 dark:text-amber-300" : "text-primary",
            )}
          >
            {!waiting && <Loader2 className="size-3 animate-spin" />}
            {phase}
          </span>
        )}
        <span
          className="flex shrink-0 items-center gap-1.5 text-[11px] text-muted-foreground"
          title="Event connection"
        >
          <span
            className={cn(
              "size-1.5 rounded-full",
              connected ? "bg-emerald-700 dark:bg-emerald-400" : "bg-amber-600 dark:bg-amber-400",
            )}
          />
          <span className="hidden sm:inline">{connection}</span>
        </span>
        <FilesButton />
      </header>
      <div
        ref={viewportRef}
        className="relative min-h-0 flex-1 overflow-y-auto overscroll-contain"
        onScroll={onScroll}
      >
        <div
          ref={contentRef}
          className="mx-auto flex w-full max-w-[1040px] flex-col gap-6 px-5 py-7 sm:px-10"
        >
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
          <Transcript items={items} turnId={state.turnId} onInspect={pause} />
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
              <Loader2 className="size-3.5 animate-spin" />
              {phase}
            </div>
          )}
        </div>
        {!following && (
          <div className="pointer-events-none sticky bottom-3 flex justify-center">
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
