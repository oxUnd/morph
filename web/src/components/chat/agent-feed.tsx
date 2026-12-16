import { useQuery } from "@tanstack/react-query";
import { ArrowLeft, RefreshCw } from "lucide-react";
import { useEffect, useMemo, useSyncExternalStore } from "react";
import { Markdown } from "@/components/markdown";
import { Button } from "@/components/ui/button";
import { PanelHeader, PanelTitle } from "@/components/ui/panel-header";
import { agentRunning, type SessionAgents } from "@/hooks/use-session-agents";
import { useSessionStreams } from "@/hooks/use-session-stream";
import { useTranscriptScroll } from "@/hooks/use-transcript-scroll";
import { useMessages } from "@/i18n";
import { agentAssignment, assignmentItems } from "@/lib/agent-question";
import { api } from "@/lib/api";
import { plansFromTranscript } from "@/lib/plan-state";
import { streamReducer } from "@/lib/stream-reducer";
import { cn } from "@/lib/utils";
import type { SessionAgent } from "@/types/agents";
import { AgentsButton, agentStatus } from "./agents-panel";
import { PlanPanel } from "./plan-panel";
import { Transcript } from "./transcript";
import { TranscriptOverlays } from "./transcript-overlays";

export function AgentFeed({
  sessionId,
  agent,
  agents,
  active,
}: {
  sessionId: string;
  agent: SessionAgent;
  agents: SessionAgents;
  active: boolean;
}) {
  const t = useMessages();

  const streams = useSessionStreams();
  const parent = streams.get(sessionId);
  const parentItems = useSyncExternalStore(
    parent.subscribe,
    () => parent.getSnapshot().state.items,
  );
  const stream = parent.getAgent(agent.agent_id);
  const view = useSyncExternalStore(stream.subscribe, stream.getSnapshot);
  useEffect(() => (active ? stream.retain() : undefined), [stream, active]);
  const running = agentRunning(agent);
  const state = useMemo(
    () =>
      !running && view.state.turnId
        ? streamReducer(view.state, {
            type: "event",
            eventId: 0,
            event: { id: 0, type: "turn_end", data: { turn_id: view.state.turnId } },
          })
        : view.state,
    [view.state, running],
  );
  const assignment = useMemo(
    () => agentAssignment(parentItems, state.items, agent.agent_id),
    [parentItems, state.items, agent.agent_id],
  );
  const runId = assignment?.binding?.runId;
  const { data: run } = useQuery({
    queryKey: ["agent-question", sessionId, agent.agent_id, runId],
    enabled: active && !!runId && !assignment?.question,
    queryFn: () => api.canvasRun(sessionId, runId ?? ""),
    select: (record) => record.value,
    retry: false,
    staleTime: 60000,
  });
  const items = useMemo(
    () => assignmentItems(state.items, assignment, run, agent.agent_id),
    [state.items, assignment, run, agent.agent_id],
  );
  const scroll = useTranscriptScroll();
  const plan = useMemo(
    () => state.plan ?? plansFromTranscript(state.items),
    [state.plan, state.items],
  );
  return (
    <section
      aria-label={t("chat.agentFeed", { 0: agent.agent_id })}
      data-agent-feed=""
      aria-hidden={!active}
      inert={!active}
      className={cn("absolute inset-0 flex min-h-0 flex-col bg-background", !active && "invisible")}
    >
      <PanelHeader>
        <Button
          size="icon-sm"
          variant="ghost"
          data-focus="back"
          aria-label={t("chat.backToMainConversation")}
          onClick={() => agents.select(null)}
        >
          <ArrowLeft />
        </Button>
        <div className="min-w-0 flex-1">
          <PanelTitle as="h1" title={agent.agent_id}>
            {agent.agent_id}
          </PanelTitle>
          <p className="text-caption text-muted-foreground">{agentStatus(agent)}</p>
        </div>
        <Button
          size="icon-sm"
          variant="ghost"
          aria-label={t("chat.refreshAgentFeed")}
          onClick={() => void stream.refresh()}
        >
          <RefreshCw />
        </Button>
        <AgentsButton agents={agents} />
      </PanelHeader>
      <div className="relative min-h-0 flex-1">
        <div
          ref={scroll.viewportRef}
          onScroll={scroll.onScroll}
          className="h-full overflow-y-auto overscroll-contain"
        >
          <div
            ref={scroll.contentRef}
            className="mx-auto flex w-full min-w-0 max-w-[1040px] flex-col gap-4 px-5 py-6 @min-[640px]/chat:px-10"
          >
            {!assignment && !view.loading && agent.description && (
              <details className="text-xs text-muted-foreground">
                <summary className="cursor-pointer">{t("common.assignment")}</summary>
                <p className="mt-2 whitespace-pre-wrap break-words">{agent.description}</p>
              </details>
            )}
            {view.loading && (
              <p role="status" className="text-xs text-muted-foreground">
                {t("chat.loadingAgentExecution")}
              </p>
            )}
            {view.error && (
              <p role="alert" className="break-words text-xs text-destructive">
                {t("chat.couldNotLoadAgentExecution")} {view.error}
              </p>
            )}
            <Transcript
              items={items}
              turnId={state.turnId}
              working={running}
              onInspect={scroll.pause}
              sessionId={sessionId}
              pending={[]}
              actionBusy={null}
              respond={async () => {}}
              inputLabel={t("common.assignment")}
              assistantLabel={agent.name || agent.agent_id}
            />
            {!state.items.some((item) => item.kind === "final") && agent.result && (
              <section aria-label={t("chat.retainedAgentReport")}>
                <p className="mb-2 text-xs text-muted-foreground">{t("common.agentReport")}</p>
                <Markdown content={agent.result} />
              </section>
            )}
            {!view.loading && !view.error && !state.items.length && !agent.result && (
              <p className="text-xs text-muted-foreground">
                {t("chat.noExecutionEventsRecordedYet")}
              </p>
            )}
          </div>
        </div>
        <TranscriptOverlays
          showLatest={scroll.showLatest}
          onLatest={scroll.jumpToLatest}
          dock={
            plan?.plans.length ? <PlanPanel state={plan} onInspect={scroll.pause} /> : undefined
          }
        />
      </div>
    </section>
  );
}
