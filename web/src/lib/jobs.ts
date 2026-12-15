import { msg } from "@/i18n";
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
      return msg("common.startingLabel");
    case "running":
      return msg("common.running");
    case "exited":
      return job.exit_code === 0
        ? msg("common.completed")
        : job.exit_code === undefined
          ? msg("common.exited")
          : msg("common.failed");
    case "signaled":
      return msg("common.signaled");
    case "timed_out":
      return msg("common.timedOut");
    case "killed":
      return msg("common.stopped");
    case "unavailable":
      return msg("common.unavailable");
    default:
      return msg("common.unknown");
  }
}

export function jobDuration(milliseconds: number): string {
  const seconds = Math.max(0, Math.floor(milliseconds / 1000));
  if (seconds < 60) return msg("common.shortSeconds", { s: seconds });
  const minutes = Math.floor(seconds / 60);
  return minutes < 60
    ? msg("common.shortMinutes", { m: minutes, s: seconds % 60 })
    : msg("common.shortHours", { h: Math.floor(minutes / 60), m: minutes % 60 });
}
