import { useQuery, useQueryClient } from "@tanstack/react-query";
import { useEffect, useState } from "react";
import { api } from "@/lib/api";
import type { SessionAgent } from "@/types/agents";

export function agentRunning(agent: SessionAgent): boolean {
  return agent.status === "queued" || agent.status === "running";
}

export function useSessionAgents(sessionId: string, running: boolean, version: number) {
  const client = useQueryClient();
  const [view, setView] = useState<{
    session: string;
    open: boolean;
    selected: string | null;
    visited: string[];
  }>({ session: sessionId, open: false, selected: null, visited: [] });
  const query = useQuery({
    queryKey: ["agents", sessionId],
    queryFn: () => api.listAgents(sessionId),
    retry: false,
    refetchInterval: (query) =>
      (view.session === sessionId && view.open) ||
      running ||
      query.state.data?.agents.some(agentRunning)
        ? 2000
        : false,
  });
  // biome-ignore lint/correctness/useExhaustiveDependencies: lifecycle and turn boundaries refresh the roster
  useEffect(() => {
    void client.invalidateQueries({ queryKey: ["agents", sessionId] });
  }, [client, sessionId, version, running]);
  const agents = query.data?.agents ?? [];
  const current = view.session === sessionId;
  return {
    agents,
    known: query.data !== undefined,
    count: agents.filter(agentRunning).length,
    open: current && view.open,
    selected: current ? agents.find((agent) => agent.agent_id === view.selected) : undefined,
    visited: current ? agents.filter((agent) => view.visited.includes(agent.agent_id)) : [],
    loading: query.isPending,
    error: query.error,
    refresh: () => client.invalidateQueries({ queryKey: ["agents", sessionId] }),
    setOpen: (open: boolean) =>
      setView((previous) => ({
        session: sessionId,
        open,
        selected: previous.session === sessionId ? previous.selected : null,
        visited: previous.session === sessionId ? previous.visited : [],
      })),
    select: (id: string | null) =>
      setView((previous) => ({
        session: sessionId,
        open: false,
        selected: id,
        visited: [
          ...new Set([
            ...(previous.session === sessionId ? previous.visited : []),
            ...(id ? [id] : []),
          ]),
        ],
      })),
  };
}

export type SessionAgents = ReturnType<typeof useSessionAgents>;
