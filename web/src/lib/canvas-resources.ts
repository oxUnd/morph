import type { CanvasDocument } from "./canvas";

export interface CanvasResource<
  T = { name?: string; document?: CanvasDocument; references_cleared?: boolean },
> {
  id: string;
  session_id: string;
  author: string;
  revision: string;
  updated_at: number;
  name?: string;
  value: T;
}

export interface CanvasRunRequest {
  request_id: string;
  revision: string;
  node_ids: string[];
  retry_of?: string;
  revision_node?: string;
  revision_version?: string;
}

export interface CanvasRunState {
  turn_id?: string;
  status: "queued" | "running" | "cancelling" | "cancelled" | "completed" | "failed";
  completed: number;
  total: number;
  error?: string;
  request: CanvasRunRequest;
  steps: {
    node_id: string;
    status: string;
    turn_id?: string;
    agent_id?: string;
    error?: string;
    error_code?: string;
    verify_until?: number;
    deadline_at?: number;
  }[];
}

export interface CanvasPresence {
  drag?: { id: string; x: number; y: number; width: number; height: number }[];
  username: string;
  selected: string[];
  cursor?: { x: number; y: number };
}

export function canvasSignal(signal?: AbortSignal): AbortSignal {
  const deadline = AbortSignal.timeout(30_000);
  return signal ? AbortSignal.any([signal, deadline]) : deadline;
}
