import { useInfiniteQuery } from "@tanstack/react-query";
import { Loader2, TriangleAlert, Upload, X } from "lucide-react";
import { useLayoutEffect, useMemo, useRef } from "react";
import { CanvasButton } from "@/components/canvas/canvas-workspace";
import { FilesButton } from "@/components/files/file-manager-provider";
import { Button } from "@/components/ui/button";
import { Notice } from "@/components/ui/notice";
import { PanelHeader } from "@/components/ui/panel-header";
import { Skeleton } from "@/components/ui/skeleton";
import { useChatAttachments } from "@/hooks/use-chat-attachments";
import { useSessionAgents } from "@/hooks/use-session-agents";
import { useSessionJobs } from "@/hooks/use-session-jobs";
import { useSessionStream } from "@/hooks/use-session-stream";
import { useTranscriptScroll } from "@/hooks/use-transcript-scroll";
import { useMessages } from "@/i18n";
import { api, errorMessage } from "@/lib/api";
import { plansFromTranscript } from "@/lib/plan-state";
import { queryKeys } from "@/lib/query-keys";
import type { StreamItem } from "@/lib/stream-reducer";
import { historyItems, mergeTranscriptItems } from "@/lib/transcript";
import { cn } from "@/lib/utils";
import { AgentFeed } from "./agent-feed";
import { AgentsButton, AgentsPanel } from "./agents-panel";
import { AttachmentPicker } from "./attachment-picker";
import { Composer } from "./composer";
import { ConversationTitle } from "./conversation-title";
import { EmptyState } from "./empty-state";
import { FeedbackQueue } from "./feedback-queue";
import { JobsButton, JobsPanel } from "./jobs-panel";
import { PlanPanel } from "./plan-panel";
import { PendingInteractionView, Transcript } from "./transcript";
import { TranscriptOverlays } from "./transcript-overlays";
import { WorkingIndicator } from "./working-indicator";

export function ChatView({ sessionId, title }: { sessionId: string; title: string }) {
  const t = useMessages();

  const {
    state,
    draft,
    files,
    resources,
    quote,
    quoteReply,
    removeQuote,
    uploading,
    uploadFiles,
    focusVersion,
    removeFile,
    removeResource,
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
  const history = useMemo(
    () => historyItems(messagesQuery.data?.pages.flatMap((page) => page.items) ?? []),
    [messagesQuery.data?.pages],
  );
  const items = useMemo(() => mergeTranscriptItems(history, state.items), [history, state.items]);
  const { pendingFeedback, transcript } = useMemo(() => {
    const pendingFeedback: Extract<StreamItem, { kind: "user" }>[] = [];
    const transcript: StreamItem[] = [];
    for (const item of items) {
      if (item.kind === "user" && item.feedback && item.delivery && item.delivery !== "delivered")
        pendingFeedback.push(item);
      else transcript.push(item);
    }
    return { pendingFeedback, transcript };
  }, [items]);
  const plan = useMemo(() => state.plan ?? plansFromTranscript(items), [state.plan, items]);
  const { viewportRef, contentRef, showLatest, onScroll, pause, jumpToLatest } =
    useTranscriptScroll();
  const running = !!state.turnId;
  const agents = useSessionAgents(sessionId, running, state.agentsVersion);
  const agentNavigation = useRef<HTMLElement>(null);
  const selectedAgentId = agents.selected?.agent_id;
  const previousAgentView = useRef<{ selected?: string; open: boolean }>({ open: false });
  useLayoutEffect(() => {
    const previous = previousAgentView.current;
    const root = agentNavigation.current;
    const activeView = selectedAgentId
      ? root?.querySelector('section[data-agent-feed][aria-hidden="false"]')
      : root?.firstElementChild;
    let target: HTMLButtonElement | null | undefined;
    if (agents.open && !previous.open)
      target = root?.querySelector<HTMLButtonElement>('button[data-focus="close-agents"]');
    else if (selectedAgentId !== previous.selected)
      target = activeView?.querySelector<HTMLButtonElement>(
        selectedAgentId ? 'button[data-focus="back"]' : 'button[data-focus="agents"]',
      );
    else if (!agents.open && previous.open)
      target = activeView?.querySelector<HTMLButtonElement>('button[data-focus="agents"]');
    target?.focus({ preventScroll: true });
    previousAgentView.current = { selected: selectedAgentId, open: agents.open };
  }, [agents.open, selectedAgentId]);
  const jobs = useSessionJobs(sessionId, running, state.jobsVersion);
  const showJobs = jobs.open || jobs.count > 0;
  const waiting = state.pending.length > 0;
  const working = running && !stopping && !waiting;
  const phase = stopping
    ? t("common.stopping")
    : waiting
      ? t("chat.waitingForYou")
      : running
        ? t("common.working")
        : sending
          ? t("common.starting")
          : "";
  const connected = state.connection === "live";
  const connection = connected
    ? t("common.connected")
    : state.connection === "connecting"
      ? t("common.connecting")
      : state.connection === "reconnecting"
        ? t("common.reconnecting")
        : t("common.offline");
  const attachmentsDisabled = !!selectedAgentId || (state.connection !== "live" && !running);
  const attachments = useChatAttachments({
    sessionId,
    disabled: attachmentsDisabled,
    onUpload: uploadFiles,
  });
  return (
    <section
      ref={agentNavigation}
      aria-label={t("common.conversation")}
      className="@container/chat relative h-full min-h-0"
      {...attachments.handlers}
    >
      <div
        aria-hidden={!!agents.selected}
        inert={!!agents.selected}
        className={cn("flex h-full min-h-0 flex-col", agents.selected && "invisible")}
      >
        <PanelHeader>
          <ConversationTitle key={sessionId} sessionId={sessionId} title={title} />
          {phase && (
            <span
              role="status"
              className={cn(
                "flex min-w-0 items-center gap-1.5 overflow-hidden text-xs [&>span]:min-w-0 [&_.working-label]:truncate",
                waiting ? "text-warning" : "text-primary",
              )}
            >
              {working ? (
                <WorkingIndicator />
              ) : (
                <>
                  {!waiting && <Loader2 className="size-3 animate-spin" />}
                  <span className="truncate">{phase}</span>
                </>
              )}
            </span>
          )}
          <span
            role="status"
            aria-label={t("chat.eventConnection", { 0: connection })}
            className="flex shrink-0 items-center gap-1.5 text-caption text-muted-foreground"
            title={t("chat.eventConnectionLabel")}
          >
            {connected ? (
              <span className="size-1.5 rounded-full bg-success" aria-hidden="true" />
            ) : (
              <TriangleAlert className="size-3 text-warning" aria-hidden="true" />
            )}
            <span className="hidden @min-[600px]/chat:inline">{connection}</span>
          </span>
          <AgentsButton agents={agents} onOpen={() => jobs.setOpen(false)} />
          <JobsButton jobs={jobs} />
          <CanvasButton hasContent={state.canvasHasContent} />
          <FilesButton />
        </PanelHeader>
        <div className="relative min-h-0 flex-1">
          <div
            ref={viewportRef}
            className="h-full overflow-y-auto overscroll-contain"
            onScroll={onScroll}
          >
            <div
              ref={contentRef}
              className="mx-auto flex w-full min-w-0 max-w-[1040px] flex-col gap-4 px-5 py-6 @min-[640px]/chat:px-10"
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
                    ? t("chat.loadingEarlierMessages")
                    : t("chat.loadEarlierMessages")}
                </Button>
              )}
              {messagesQuery.isError && (
                <div role="alert" className="flex items-center gap-2 text-xs text-destructive">
                  <span className="flex-1">
                    {t("chat.couldNotLoadHistory")} {errorMessage(messagesQuery.error)}
                  </span>
                  <Button variant="ghost" size="sm" onClick={() => void messagesQuery.refetch()}>
                    {t("common.retry")}
                  </Button>
                </div>
              )}
              {messagesQuery.isPending && !items.length && (
                <div role="status" aria-label={t("chat.loadingConversation")} className="space-y-3">
                  <Skeleton className="h-4 w-48" />
                  <Skeleton className="h-4 w-3/4" />
                </div>
              )}
              {!messagesQuery.isPending && !items.length && <EmptyState onPick={setDraft} />}
              <Transcript
                items={transcript}
                turnId={state.turnId}
                working={running}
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
              {(running || sending) && !working && (
                <div
                  role="status"
                  className="flex items-center gap-2 text-xs text-muted-foreground"
                >
                  {!waiting && <Loader2 className="size-3.5 animate-spin" />}
                  {phase}
                </div>
              )}
            </div>
          </div>
          <TranscriptOverlays
            showLatest={showLatest}
            onLatest={jumpToLatest}
            dock={
              plan?.plans.length || showJobs ? (
                <>
                  {showJobs && <JobsPanel jobs={jobs} onInspect={pause} />}
                  {plan?.plans.length ? (
                    <PlanPanel
                      key={sessionId}
                      state={plan}
                      collapsed={jobs.open || agents.open}
                      onInspect={() => {
                        jobs.setOpen(false);
                        agents.setOpen(false);
                      }}
                    />
                  ) : null}
                </>
              ) : undefined
            }
          />
        </div>
        <div className="mx-auto w-full min-w-0 max-w-[1040px] shrink-0 px-5 pb-5 pt-2 @min-[640px]/chat:px-10">
          {pendingFeedback.length > 0 && (
            <FeedbackQueue
              key={`feedback:${sessionId}`}
              items={pendingFeedback}
              sessionId={sessionId}
            />
          )}
          {attachments.failure && (
            <Notice className="mb-3 flex flex-wrap items-center gap-2">
              <TriangleAlert className="size-4 shrink-0" />
              <span className="min-w-0 flex-1 break-words">
                {t("chat.filesCouldNotBeAttached")} {attachments.failure.message}
              </span>
              {attachments.failure.files.length > 0 && (
                <Button
                  variant="outline"
                  size="sm"
                  aria-label={t("chat.retryFailedAttachments")}
                  disabled={attachmentsDisabled || uploading > 0}
                  onClick={() => {
                    if (actionError === attachments.failure?.message) clearActionError();
                    attachments.retry();
                  }}
                >
                  {t("common.retryUpload")}
                </Button>
              )}
              <Button
                variant="ghost"
                size="icon-sm"
                aria-label={t("chat.discardFailedAttachments")}
                onClick={() => {
                  if (actionError === attachments.failure?.message) clearActionError();
                  attachments.discard();
                }}
              >
                <X />
              </Button>
            </Notice>
          )}
          {actionError && actionError !== attachments.failure?.message && (
            <Notice className="mb-3 flex items-center gap-2">
              <TriangleAlert className="size-4 shrink-0" />
              <span className="min-w-0 flex-1">{actionError}</span>
              <Button variant="ghost" size="sm" onClick={clearActionError}>
                {t("common.dismiss")}
              </Button>
            </Notice>
          )}
          <Composer
            key={sessionId}
            sessionId={sessionId}
            value={draft}
            files={files}
            resources={resources}
            onRemoveResource={removeResource}
            quote={quote}
            onRemoveQuote={removeQuote}
            focusVersion={focusVersion}
            onRemoveFile={removeFile}
            uploading={uploading > 0}
            attachmentPicker={
              <AttachmentPicker
                disabled={attachmentsDisabled || uploading > 0}
                {...attachments.picker}
              />
            }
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
      {agents.visited.map((agent) => (
        <AgentFeed
          key={`${sessionId}:${agent.agent_id}`}
          sessionId={sessionId}
          agent={agent}
          agents={agents}
          active={agents.selected?.agent_id === agent.agent_id}
        />
      ))}
      {agents.open && <AgentsPanel agents={agents} />}
      {attachments.dragging && (
        <div
          role="status"
          aria-live="polite"
          className="pointer-events-none absolute inset-3 z-50 flex flex-col items-center justify-center gap-3 rounded-xl border-2 border-dashed border-primary bg-background/95 px-6 text-center"
        >
          <Upload className="size-7 text-primary" aria-hidden="true" />
          <p className="text-lg font-medium">{t("chat.dropFilesToAttach")}</p>
          <p className="text-sm text-muted-foreground">{t("chat.dropFilesHint")}</p>
        </div>
      )}
    </section>
  );
}
