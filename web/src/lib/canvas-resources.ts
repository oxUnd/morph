import type { CanvasQuestion } from "@/lib/canvas-question";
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
  questions?: CanvasQuestion[];
  turn_id?: string;
  status: "queued" | "running" | "cancelling" | "cancelled" | "completed" | "failed";
  completed: number;
  total: number;
  error?: string;
  request: CanvasRunRequest;
  steps: {
    node_id: string;
    prompt?: string;
    contract?: { modality?: CanvasQuestion["modality"] };
    settings?: CanvasQuestion["settings"];
    status: string;
    turn_id?: string;
    agent_id?: string;
    error?: string;
    error_code?: string;
    retry?: "never" | "query_only" | "change_model";
    provider_code?: string;
    phase?: "prepare" | "submit" | "query" | "download";
    field?: string;
    stage?: string;
    verify_until?: number;
    deadline_at?: number;
  }[];
}

export const canvasRecoveryMessages = {
  endpoint_closed: "canvas.endpointClosed",
  media_privacy: "canvas.reviewPrivacy",
  media_copyright: "canvas.reviewCopyright",
  media_policy: "canvas.reviewOther",
  submission_pending: "canvas.reviewPending",
  dependency_blocked: "canvas.reviewDependency",
  needs_user: "canvas.reviewAccess",
  transient: "canvas.retryLimit",
  fatal: "canvas.retryStopped",
} as const;

export function canvasRecoveryMessage(code?: string) {
  return code && Object.hasOwn(canvasRecoveryMessages, code)
    ? canvasRecoveryMessages[code as keyof typeof canvasRecoveryMessages]
    : undefined;
}

export function canRetryCanvasStep(step: CanvasRunState["steps"][number]) {
  return (
    !step.retry &&
    !canvasRecoveryMessage(step.error_code) &&
    !["completed", "reused"].includes(step.status)
  );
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
