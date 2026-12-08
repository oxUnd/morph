export interface SessionAgent {
  agent_id: string;
  name: string;
  description: string;
  activity: string;
  result: string;
  status: string;
  started_at_ms: number;
  ended_at_ms: number;
  error_code: number;
}

export interface AgentRuntimeEvent {
  name: string;
  phase?: string;
  message?: string;
  turn_id?: string;
  data: Record<string, unknown>;
}

export interface AgentEventSnapshot {
  events: string[];
  sequence: number;
}
