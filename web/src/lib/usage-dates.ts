import { msg } from "@/i18n";
import type { TokenUsageFilter } from "@/types/admin";

export const DAY_MS = 86400000;
export const utcDate = (value: Date) => value.toISOString().slice(0, 10);
export const dateEpoch = (value: string) => Date.parse(`${value}T00:00:00Z`);

export function presetRange(
  preset: string,
  now = new Date(),
): Pick<TokenUsageFilter, "from" | "to"> {
  const to = utcDate(now);
  const today = dateEpoch(to);
  if (preset === "all") return { from: "", to: "" };
  if (preset === "month") return { from: `${to.slice(0, 7)}-01`, to };
  return { from: utcDate(new Date(today - (preset === "7" ? 6 : 29) * DAY_MS)), to };
}

export function validRange(from: string, to: string): boolean {
  const start = dateEpoch(from),
    end = dateEpoch(to);
  return (
    /^\d{4}-\d{2}-\d{2}$/.test(from) &&
    /^\d{4}-\d{2}-\d{2}$/.test(to) &&
    Number.isFinite(start) &&
    Number.isFinite(end) &&
    start >= 0 &&
    utcDate(new Date(start)) === from &&
    utcDate(new Date(end)) === to &&
    end >= start &&
    end - start < 366 * DAY_MS
  );
}

export function rangeLabel(filter: TokenUsageFilter): string {
  return filter.from ? `${filter.from} – ${filter.to} · UTC` : msg("common.allTime");
}
