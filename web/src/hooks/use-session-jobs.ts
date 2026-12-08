import { useQuery, useQueryClient } from "@tanstack/react-query";
import { useEffect, useState } from "react";
import { api } from "@/lib/api";
import { jobRunning } from "@/lib/jobs";

export function useSessionJobs(sessionId: string, running: boolean, version: number) {
  const client = useQueryClient();
  const [view, setView] = useState<{ session: string; open: boolean; selected: string | null }>({
    session: sessionId,
    open: false,
    selected: null,
  });
  const open = view.session === sessionId && view.open;
  const list = useQuery({
    retry: false,
    queryKey: ["jobs", sessionId],
    queryFn: () => api.listJobs(sessionId),
    refetchInterval: (query) =>
      open || running || query.state.data?.some(jobRunning) ? 2000 : false,
  });
  const jobs = list.data ?? [];
  const selected =
    view.session === sessionId ? jobs.find((job) => job.session_id === view.selected) : undefined;
  const detail = useQuery({
    retry: false,
    queryKey: ["jobs", sessionId, selected?.session_id],
    queryFn: () => api.readJob(sessionId, selected?.session_id ?? ""),
    enabled: open && !!selected,
    refetchInterval: (query) => {
      const job = query.state.data ?? selected;
      return open && job && jobRunning(job) ? 2000 : false;
    },
  });
  // biome-ignore lint/correctness/useExhaustiveDependencies: lifecycle events and turn boundaries refresh retained process state
  useEffect(() => {
    void client.invalidateQueries({ queryKey: ["jobs", sessionId] });
  }, [client, sessionId, version, running]);
  return {
    jobs,
    open,
    selected,
    detail: detail.data,
    loading: list.isPending,
    error: list.error,
    detailLoading: detail.isFetching,
    detailError: detail.error,
    count: jobs.filter(jobRunning).length,
    setOpen: (value: boolean) =>
      setView((current) => ({
        session: sessionId,
        open: value,
        selected: current.session === sessionId ? current.selected : null,
      })),
    select: (id: string | null) => setView({ session: sessionId, open: true, selected: id }),
    refresh: () => client.invalidateQueries({ queryKey: ["jobs", sessionId] }),
  };
}

export type SessionJobs = ReturnType<typeof useSessionJobs>;
