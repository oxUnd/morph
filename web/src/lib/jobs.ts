export interface ProcessJob {
  session_id: string;
  turn_id?: string;
  description: string;
  command: string;
  workdir: string;
  status: string;
  duration_ms: number;
  service?: boolean;
  monitor?: boolean;
  notify_only?: boolean;
  exit_code?: number;
  signal?: number;
  stdout?: string;
  stderr?: string;
  stdout_truncated?: boolean;
  stderr_truncated?: boolean;
  stdout_unrecoverable_bytes?: number;
  stderr_unrecoverable_bytes?: number;
}

export function jobRunning(job: ProcessJob): boolean {
  return job.status === "starting" || job.status === "running";
}

export function jobLabel(job: ProcessJob): string {
  switch (job.status) {
    case "starting":
      return "Starting";
    case "running":
      return "Running";
    case "exited":
      return job.exit_code === 0 ? "Completed" : job.exit_code === undefined ? "Exited" : "Failed";
    case "signaled":
      return "Signaled";
    case "timed_out":
      return "Timed out";
    case "killed":
      return "Stopped";
    case "unavailable":
      return "Unavailable";
    default:
      return "Unknown";
  }
}

export function jobDuration(milliseconds: number): string {
  const seconds = Math.max(0, Math.floor(milliseconds / 1000));
  if (seconds < 60) return `${seconds}s`;
  const minutes = Math.floor(seconds / 60);
  return minutes < 60
    ? `${minutes}m ${seconds % 60}s`
    : `${Math.floor(minutes / 60)}h ${minutes % 60}m`;
}
