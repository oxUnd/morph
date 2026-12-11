import { Check, Loader2, RefreshCw, TriangleAlert, Users, X } from "lucide-react";
import { useId } from "react";
import { Button } from "@/components/ui/button";
import { agentRunning, type SessionAgents } from "@/hooks/use-session-agents";
import { errorMessage } from "@/lib/api";
import type { SessionAgent } from "@/types/agents";

export function agentStatus(agent: SessionAgent): string {
  return (
    (
      {
        queued: "Queued",
        running: "Running",
        completed: "Completed",
        interrupted: "Interrupted",
        failed: "Failed",
      } as Record<string, string>
    )[agent.status] || "Unknown"
  );
}

export function AgentsButton({ agents, onOpen }: { agents: SessionAgents; onOpen?: () => void }) {
  return (
    <Button
      size="sm"
      variant={agents.open ? "secondary" : "ghost"}
      aria-label="View session agents"
      aria-expanded={agents.open}
      onClick={() => {
        if (!agents.open) onOpen?.();
        agents.setOpen(!agents.open);
      }}
    >
      <Users />
      <span className="hidden @min-[600px]/chat:inline">Agents</span>
      {agents.known && !agents.error && agents.count > 0 && (
        <span className="tabular-nums">{agents.count}</span>
      )}
    </Button>
  );
}

export function AgentsPanel({ agents }: { agents: SessionAgents }) {
  const labelId = useId();
  return (
    <aside
      aria-label="Session agents"
      className="absolute right-5 top-16 z-30 w-[calc(100%-2.5rem)] max-w-sm overflow-hidden rounded-xl bg-card shadow-md sm:right-8"
    >
      <div className="flex items-center gap-2 px-3 py-2 text-xs">
        <Users className="size-4 text-primary" />
        <h2 className="min-w-0 flex-1 font-medium">Agents</h2>
        {agents.known && (
          <span className="text-muted-foreground tabular-nums">
            {agents.count} running{agents.error ? " · last known" : ""}
          </span>
        )}
        <Button
          variant="ghost"
          size="icon-sm"
          aria-label="Refresh agents"
          onClick={() => void agents.refresh()}
        >
          <RefreshCw />
        </Button>
        <Button
          variant="ghost"
          size="icon-sm"
          aria-label="Close agents"
          onClick={() => agents.setOpen(false)}
        >
          <X />
        </Button>
      </div>
      <section
        aria-label="Agent list"
        className="max-h-[55dvh] overflow-y-auto overscroll-contain px-3 pb-3"
      >
        {agents.loading && (
          <p role="status" className="py-2 text-xs text-muted-foreground">
            Loading agents…
          </p>
        )}
        {agents.error && (
          <p role="alert" className="break-words py-2 text-xs text-destructive">
            Could not load agents: {errorMessage(agents.error)}
          </p>
        )}
        {!agents.loading && !agents.error && !agents.agents.length && (
          <p className="py-2 text-xs text-muted-foreground">No sub-agents in this conversation.</p>
        )}
        <span id={`${labelId}-action`} className="sr-only">
          Open agent
        </span>
        <ul className="space-y-1">
          {agents.agents.map((agent, index) => {
            const nameId = `${labelId}-${index}-name`;
            const detailId = `${labelId}-${index}-detail`;
            const Icon = agentRunning(agent)
              ? Loader2
              : agent.status === "completed"
                ? Check
                : TriangleAlert;
            return (
              <li key={agent.agent_id}>
                <button
                  type="button"
                  aria-labelledby={`${labelId}-action ${nameId}`}
                  aria-describedby={detailId}
                  className="flex w-full items-start gap-2 rounded py-2 text-left text-xs outline-none hover:bg-muted/50 focus-visible:ring-2 focus-visible:ring-inset focus-visible:ring-ring"
                  onClick={() => agents.select(agent.agent_id)}
                >
                  <Icon
                    className={`mt-0.5 size-4 shrink-0 text-primary ${agentRunning(agent) ? "animate-spin motion-reduce:animate-none" : ""}`}
                  />
                  <span className="min-w-0 flex-1">
                    <span id={nameId} className="block break-all font-medium">
                      {agent.agent_id}
                    </span>
                    <span id={detailId}>
                      <span className="mt-1 block text-muted-foreground">
                        {agentStatus(agent)}
                        {agent.activity ? ` · ${agent.activity}` : ""}
                      </span>
                      <span className="mt-1 line-clamp-2 break-words [overflow-wrap:anywhere]">
                        {agent.description}
                      </span>
                    </span>
                  </span>
                </button>
              </li>
            );
          })}
        </ul>
      </section>
    </aside>
  );
}
