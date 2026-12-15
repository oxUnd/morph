import { type ClassValue, clsx } from "clsx";
import { extendTailwindMerge } from "tailwind-merge";
import { locale, msg } from "@/i18n";

const twMerge = extendTailwindMerge({
  extend: { theme: { text: ["caption", "detail", "reading", "brand", "page", "display"] } },
});

export function cn(...inputs: ClassValue[]) {
  return twMerge(clsx(inputs));
}

export function formatMaybeJson(value: unknown): string {
  if (typeof value === "string") {
    try {
      return JSON.stringify(JSON.parse(value), null, 2);
    } catch {
      return value;
    }
  }
  try {
    return JSON.stringify(value, null, 2);
  } catch {
    return String(value);
  }
}

export function formatDateTime(unixSeconds: number): string {
  if (!Number.isFinite(unixSeconds) || unixSeconds <= 0) return "";
  const ms = unixSeconds > 1e12 ? unixSeconds : unixSeconds * 1000;
  return new Intl.DateTimeFormat(locale(), {
    month: "short",
    day: "numeric",
    hour: "2-digit",
    minute: "2-digit",
  }).format(new Date(ms));
}

export function formatSessionTitle(name: string | null | undefined, title?: string | null): string {
  if (title) return title;
  if (!name || /^session_[0-9a-f]{16}$/.test(name)) return msg("common.newChat");
  return name;
}

export function formatBytes(bytes: number): string {
  if (!Number.isFinite(bytes) || bytes <= 0) return "0 B";
  const units = ["B", "KB", "MB", "GB"];
  const index = Math.min(Math.floor(Math.log(bytes) / Math.log(1024)), units.length - 1);
  const value = bytes / 1024 ** index;
  return `${value >= 10 || index === 0 ? value.toFixed(0) : value.toFixed(1)} ${units[index]}`;
}

export function shortId(value: string | null | undefined): string {
  if (!value) return "";
  return value.length > 10 ? `${value.slice(0, 8)}…` : value;
}
