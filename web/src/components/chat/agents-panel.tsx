import { Check, Loader2, RefreshCw, TriangleAlert, Users } from "lucide-react";
import { useId } from "react";
import { Button } from "@/components/ui/button";
import { CloseButton } from "@/components/ui/close-button";
import { PanelToggle } from "@/components/ui/panel-toggle";
import { agentRunning, type SessionAgents } from "@/hooks/use-session-agents";
import { msg, useMessages } from "@/i18n";
import { errorMessage } from "@/lib/api";
import type { SessionAgent } from "@/types/agents";

export function agentStatus(agent: SessionAgent): string {
  return (
    (
      {
        queued: msg("common.queuedLabel"),
        running: msg("common.running"),
        completed: msg("common.completed"),
        interrupted: msg("common.interrupted"),
        failed: msg("common.failed"),
      } as Record<string, string>
    )[agent.status] || msg("common.unknown")
  );
}

export function AgentsButton({ agents, onOpen }: { agents: SessionAgents; onOpen?: () => void }) {
  const t = useMessages();

  return (
    <PanelToggle
      icon={Users}
      label={t("common.agents")}
      open={agents.open}
      focusTarget="agents"
      accessibleLabel={t("chat.viewSessionAgents")}
      count={agents.known && !agents.error ? agents.count : undefined}
      onClick={() => {
        if (!agents.open) onOpen?.();
        agents.setOpen(!agents.open);
      }}
    />
  );
}

export function AgentsPanel({ agents }: { agents: SessionAgents }) {
  const t = useMessages();

  const labelId = useId();
  return (
    <aside
      aria-label={t("chat.sessionAgents")}
      className="absolute right-5 top-16 z-30 w-[calc(100%-2.5rem)] max-w-sm overflow-hidden rounded-xl bg-card shadow-md sm:right-8"
    >
      <div className="flex items-center gap-2 px-3 py-2 text-xs">
        <Users className="size-4 text-primary" />
        <h2 className="min-w-0 flex-1 font-medium">{t("common.agents")}</h2>
        {agents.known && (
          <span className="text-muted-foreground tabular-nums">
            {agents.count} {t("common.runningLabel")}
            {agents.error ? t("chat.lastKnown") : ""}
          </span>
        )}
        <Button
          variant="ghost"
          size="icon-sm"
          aria-label={t("chat.refreshAgents")}
          onClick={() => void agents.refresh()}
        >
          <RefreshCw />
        </Button>
        <CloseButton
          data-focus="close-agents"
          aria-label={t("common.closeAgents")}
          onClick={() => agents.setOpen(false)}
        />
      </div>
      <section
        aria-label={t("common.agentList")}
        className="max-h-[55dvh] overflow-y-auto overscroll-contain px-3 pb-3"
      >
        {agents.loading && (
          <p role="status" className="py-2 text-xs text-muted-foreground">
            {t("chat.loadingAgents")}
          </p>
        )}
        {agents.error && (
          <p role="alert" className="break-words py-2 text-xs text-destructive">
            {t("chat.couldNotLoadAgents")} {errorMessage(agents.error)}
          </p>
        )}
        {!agents.loading && !agents.error && !agents.agents.length && (
          <p className="py-2 text-xs text-muted-foreground">
            {t("chat.noSubAgentsInThisConversation")}
          </p>
        )}
        <span id={`${labelId}-action`} className="sr-only">
          {t("common.openAgent")}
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
