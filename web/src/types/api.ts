import type { CanvasQuestion } from "@/lib/canvas-question";
export interface HealthResponse {
  status: string;
  setup_required: boolean;
  signup_enabled?: boolean;
  invitation_required?: boolean;
  ts: number;
  runtime?: { interface: string; users: number; sessions: number };
  metrics?: {
    requests_total: number;
    active: number;
    "2xx": number;
    "4xx": number;
    "5xx": number;
  };
}

export interface LoginResponse {
  token: string;
  user_id: string;
  username: string;
  role: string;
  expires_at: number;
}

export interface SessionSummary {
  id: string;
  title?: string;
  name: string;
  model: string;
  created_at: number;
  updated_at: number;
}

export interface SessionListResponse {
  items: SessionSummary[];
  limit: number;
  offset: number;
  has_more: boolean;
}

export type ResponseRating = "up" | "down" | null;

export interface SessionMessage {
  canvas_questions?: CanvasQuestion[];
  feedback_id?: string;
  feedback_rating?: ResponseRating;
  id: string | number;
  sequence_no?: number;
  kind?: string;
  tool_name?: string;
  tool_call_id?: string;
  artifacts?: ArtifactData[];
  payload_json?: string;
  role: string;
  content: string;
  turn_id: string | null;
  token_count: number;
  compressed: number;
  created_at: number;
}

export interface MessageListResponse {
  next_before_sequence?: number;
  items: SessionMessage[];
  limit: number;
  has_more: boolean;
}

export interface CreateSessionResponse {
  id: string;
}

export interface ActionResponse {
  accepted: boolean;
}

export interface AskUserData {
  request_id: string;
  question: string;
  choices: string[];
  selection_mode: "single" | "multi" | string;
  min_choices: number;
  max_choices: number;
  recommended_indices: number[];
  response_policy?: "optional" | "required";
  timeout_seconds?: number;
}

interface ApprovalSource {
  agent_id?: string;
  source_turn_id?: string;
  canvas_node_id?: string;
}

export interface ToolApprovalData extends ApprovalSource {
  reason?: string;
  request_id?: string;
  tool: string;
  args: unknown;
}

export interface OperationApprovalData extends ApprovalSource {
  request_id?: string;
  tool: string;
  action: string;
  target: string;
  scope: string;
  reason: string;
  access?: string;
  programs?: string[];
}

export interface ArtifactData {
  id: string;
  kind: "image" | "video" | "file" | string;
  mime: string;
  filename: string;
  size_bytes: number;
  url: string;
  turn_id: string;
  generation?: {
    prompt?: string;
    tool?: string;
    tool_call_id?: string;
    turn_id?: string;
    agent_id?: string;
  };
}

export interface ArtifactListResponse {
  items: ArtifactData[];
  offset: number;
  limit: number;
  has_more: boolean;
}
