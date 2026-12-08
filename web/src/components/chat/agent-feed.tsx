import { ArrowDown, ArrowLeft, RefreshCw } from "lucide-react";
import { useEffect, useMemo, useSyncExternalStore } from "react";
import { Markdown } from "@/components/markdown";
import { Button } from "@/components/ui/button";
import { agentRunning, type SessionAgents } from "@/hooks/use-session-agents";
import { useSessionStreams } from "@/hooks/use-session-stream";
import { useTranscriptScroll } from "@/hooks/use-transcript-scroll";
import { streamReducer } from "@/lib/stream-reducer";
import { cn } from "@/lib/utils";
import type { SessionAgent } from "@/types/agents";
import { AgentsButton, agentStatus } from "./agents-panel";
import { Transcript } from "./transcript";
import { WorkingIndicator } from "./working-indicator";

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
  const streams = useSessionStreams();
  const stream = streams.get(sessionId).getAgent(agent.agent_id);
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
  const scroll = useTranscriptScroll();
  return (
    <section
      aria-label={`Agent feed ${agent.agent_id}`}
      aria-hidden={!active}
      inert={!active}
      className={cn("absolute inset-0 flex min-h-0 flex-col bg-background", !active && "invisible")}
    >
      <header className="flex min-h-[60px] shrink-0 items-center gap-2 border-b border-border px-5 sm:px-8">
        <Button
          size="icon-sm"
          variant="ghost"
          aria-label="Back to main conversation"
          onClick={() => agents.select(null)}
        >
          <ArrowLeft />
        </Button>
        <div className="min-w-0 flex-1">
          <h1 className="truncate text-sm font-medium" title={agent.agent_id}>
            {agent.agent_id}
          </h1>
          <p className="text-[11px] text-muted-foreground">{agentStatus(agent)}</p>
        </div>
        <Button
          size="icon-sm"
          variant="ghost"
          aria-label="Refresh agent feed"
          onClick={() => void stream.refresh()}
        >
          <RefreshCw />
        </Button>
        <AgentsButton agents={agents} />
      </header>
      <div className="relative min-h-0 flex-1">
        <div
          ref={scroll.viewportRef}
          onScroll={scroll.onScroll}
          className="h-full overflow-y-auto overscroll-contain"
        >
          <div
            ref={scroll.contentRef}
            className="mx-auto flex w-full max-w-[1040px] flex-col gap-4 px-5 py-6 sm:px-10"
          >
            <details className="text-xs text-muted-foreground">
              <summary className="cursor-pointer">Assignment</summary>
              <p className="mt-2 whitespace-pre-wrap break-words">{agent.description}</p>
            </details>
            {view.loading && (
              <p role="status" className="text-xs text-muted-foreground">
                Loading agent execution…
              </p>
            )}
            {view.error && (
              <p role="alert" className="break-words text-xs text-destructive">
                Could not load agent execution: {view.error}
              </p>
            )}
            <Transcript
              items={state.items}
              turnId={state.turnId}
              working={running}
              onInspect={scroll.pause}
              sessionId={sessionId}
              pending={[]}
              actionBusy={null}
              respond={async () => {}}
              inputLabel="Assignment"
              assistantLabel={agent.name || agent.agent_id}
            />
            {!state.items.some((item) => item.kind === "final") && agent.result && (
              <section aria-label="Retained agent report">
                <p className="mb-2 text-xs text-muted-foreground">Agent report</p>
                <Markdown content={agent.result} />
              </section>
            )}
            {!view.loading && !view.error && !state.items.length && !agent.result && (
              <p className="text-xs text-muted-foreground">No execution events recorded yet.</p>
            )}
            {running && (
              <div className="flex items-center gap-2 text-xs text-muted-foreground">
                <WorkingIndicator />
                {agent.activity}
              </div>
            )}
          </div>
        </div>
        {scroll.showLatest && (
          <div className="pointer-events-none absolute inset-x-0 bottom-3 flex justify-center">
            <Button
              size="sm"
              variant="outline"
              className="pointer-events-auto bg-background"
              onClick={scroll.jumpToLatest}
            >
              <ArrowDown />
              Latest messages
            </Button>
          </div>
        )}
      </div>
    </section>
  );
}
