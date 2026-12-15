import { locale, useMessages } from "@/i18n";
import type { ManagedFile } from "@/lib/files";
import { cn } from "@/lib/utils";

function Timestamp({ value, label }: { value: number | null | undefined; label: string }) {
  const t = useMessages();

  const date = typeof value === "number" && value > 0 ? new Date(value * 1000) : null;
  const valid = date && Number.isFinite(date.getTime());
  return (
    <span className="flex items-baseline justify-between gap-2 whitespace-nowrap">
      <span>{label}</span>
      {valid ? (
        <time dateTime={date.toISOString()} title={date.toLocaleString(locale())}>
          {date.toLocaleString(locale(), {
            month: "2-digit",
            day: "2-digit",
            hour: "2-digit",
            minute: "2-digit",
            hourCycle: "h23",
          })}
        </time>
      ) : (
        <span title={t("files.timeUnavailable", { 0: label })}>—</span>
      )}
    </span>
  );
}

export function FileTimestamps({
  file,
  id,
  className,
}: {
  file: ManagedFile;
  id: string;
  className?: string;
}) {
  const t = useMessages();

  return (
    <span
      id={id}
      className={cn(
        "block text-xs tabular-nums text-muted-foreground [&>span:first-child]:sr-only [&>span:last-child>span:first-child]:sr-only",
        className,
      )}
    >
      <Timestamp label={t("common.created")} value={file.created_at} />
      <Timestamp label={t("common.modified")} value={file.modified_at} />
    </span>
  );
}
