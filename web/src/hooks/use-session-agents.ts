import { useQuery, useQueryClient } from "@tanstack/react-query";
import { useRouter, useSearch } from "@tanstack/react-router";
import { useEffect, useState } from "react";
import { api } from "@/lib/api";
import type { SessionAgent } from "@/types/agents";

export function agentRunning(agent: SessionAgent): boolean {
  return agent.status === "queued" || agent.status === "running";
}

export function useSessionAgents(sessionId: string, running: boolean, version: number) {
  const client = useQueryClient();
  const router = useRouter();
  const { agent: selected } = useSearch({ from: "/sessions/$sessionId" });
  const [view, setView] = useState<{
    session: string;
    open: boolean;
    visited: string[];
  }>({ session: sessionId, open: false, visited: [] });
  useEffect(() => {
    setView((previous) => ({
      session: sessionId,
      open: false,
      visited: [
        ...new Set([
          ...(previous.session === sessionId ? previous.visited : []),
          ...(selected ? [selected] : []),
        ]),
      ],
    }));
  }, [sessionId, selected]);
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
    selected: agents.find((agent) => agent.agent_id === selected),
    visited: agents.filter(
      (agent) => agent.agent_id === selected || (current && view.visited.includes(agent.agent_id)),
    ),
    loading: query.isPending,
    error: query.error,
    refresh: () => client.invalidateQueries({ queryKey: ["agents", sessionId] }),
    setOpen: (open: boolean) =>
      setView((previous) => ({
        session: sessionId,
        open,
        visited: previous.session === sessionId ? previous.visited : [],
      })),
    select: (id: string | null) => {
      setView((previous) => ({ ...previous, open: false }));
      if (id === (selected ?? null)) return;
      const state = router.history.location.state;
      const returnTo = state.agentReturn;
      const mainIndex = !selected
        ? state.__TSR_index
        : returnTo?.sessionId === sessionId &&
            Number.isInteger(returnTo.index) &&
            returnTo.index >= 0 &&
            returnTo.index < state.__TSR_index
          ? returnTo.index
          : undefined;
      if (id === null && mainIndex !== undefined) {
        router.history.go(mainIndex - state.__TSR_index);
        return;
      }
      void router.navigate({
        to: "/sessions/$sessionId",
        params: { sessionId },
        search: (previous) => ({ ...previous, agent: id ?? undefined }),
        state: (previous) => ({
          ...previous,
          agentReturn: id && mainIndex !== undefined ? { sessionId, index: mainIndex } : undefined,
        }),
        replace: id === null,
        resetScroll: false,
      });
    },
  };
}

export type SessionAgents = ReturnType<typeof useSessionAgents>;
