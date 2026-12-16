import type { StreamItem } from "./stream-reducer";
import { type TranscriptRow, toolRows } from "./tool-presentation";

export interface ProcessGroup {
  kind: "process";
  id: string;
  turnId: string;
  rows: TranscriptRow[];
  startedAt?: number;
  endedAt?: number;
  closed: boolean;
}

export type ProcessRow = Exclude<TranscriptRow, { kind: "tool_run" }> | ProcessGroup;

function createProcessGroup(turnId: string, anchor: string, startedAt?: number): ProcessGroup {
  return {
    kind: "process",
    id: `process-${JSON.stringify([turnId, anchor])}`,
    turnId,
    rows: [],
    startedAt,
    closed: false,
  };
}

// Group presentation only. Calls keep their first-event position and lifecycle
// identity; human input, answers and interactions remain transcript boundaries.
export function processRows(items: StreamItem[], activeTurnId?: string | null): ProcessRow[] {
  const rows: ProcessRow[] = [];
  let group: ProcessGroup | undefined;
  let boundary: TranscriptRow | undefined;
  let anchor = "start";
  let hasActiveProcess = false;
  for (const row of toolRows(items)) {
    const content = row.kind === "reasoning" && row.source === "thought" && !row.callAnchor;
    if (
      activeTurnId &&
      row.turnId === activeTurnId &&
      !hasActiveProcess &&
      (content || row.kind === "final")
    ) {
      group = createProcessGroup(activeTurnId, anchor, row.startedAt);
      rows.push(group);
      hasActiveProcess = true;
    }
    if (
      content ||
      row.kind === "user" ||
      row.kind === "final" ||
      row.kind === "interaction" ||
      row.kind === "error"
    ) {
      if (group) {
        group.closed = true;
        const end = row.endedAt ?? row.startedAt;
        if (row.turnId === group.turnId && end !== undefined)
          group.endedAt = Math.max(group.endedAt ?? end, end);
      }
      group = undefined;
      rows.push(row);
      boundary = row;
      anchor = row.id;
      if (activeTurnId && row.kind === "user" && row.turnId === activeTurnId && !hasActiveProcess) {
        group = createProcessGroup(activeTurnId, anchor, row.endedAt ?? row.startedAt);
        rows.push(group);
        hasActiveProcess = true;
      }
      continue;
    }
    if (!group || group.turnId !== row.turnId) {
      if (group) {
        group.closed = true;
        anchor = group.id;
      }
      group = createProcessGroup(
        row.turnId ?? "",
        anchor,
        boundary?.kind === "user" && boundary.turnId === row.turnId
          ? (boundary.endedAt ?? boundary.startedAt)
          : undefined,
      );
      rows.push(group);
      if (row.turnId === activeTurnId) hasActiveProcess = true;
    }
    group.rows.push(row);
    for (const event of row.kind === "tool_run" ? row.events : [row]) {
      if (event.startedAt !== undefined)
        group.startedAt = Math.min(group.startedAt ?? event.startedAt, event.startedAt);
      if (event.endedAt !== undefined)
        group.endedAt = Math.max(group.endedAt ?? event.endedAt, event.endedAt);
    }
    boundary = undefined;
  }
  if (activeTurnId && !hasActiveProcess) rows.push(createProcessGroup(activeTurnId, anchor));
  return rows;
}

export function processDuration(
  group: Pick<ProcessGroup, "startedAt" | "endedAt">,
  now?: number,
): number | undefined {
  const end = now ?? group.endedAt;
  return group.startedAt === undefined || end === undefined
    ? undefined
    : Math.max(0, Math.round((end - group.startedAt) / 1000));
}
