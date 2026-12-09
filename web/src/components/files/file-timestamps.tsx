import type { ManagedFile } from "@/lib/files";
import { cn } from "@/lib/utils";

function Timestamp({ value, label }: { value: number | null | undefined; label: string }) {
  const date = typeof value === "number" && value > 0 ? new Date(value * 1000) : null;
  const valid = date && Number.isFinite(date.getTime());
  return (
    <span className="flex items-baseline justify-between gap-2 whitespace-nowrap">
      <span>{label}</span>
      {valid ? (
        <time dateTime={date.toISOString()} title={date.toLocaleString()}>
          {date.toLocaleString(undefined, {
            year: "numeric",
            month: "2-digit",
            day: "2-digit",
            hour: "2-digit",
            minute: "2-digit",
            hourCycle: "h23",
          })}
        </time>
      ) : (
        <span title={`${label} time unavailable`}>—</span>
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
  return (
    <span
      id={id}
      className={cn(
        "col-span-2 col-start-1 row-start-2 grid gap-x-5 gap-y-0.5 pl-7 text-xs tabular-nums text-muted-foreground @min-[520px]:col-span-1 @min-[520px]:col-start-2 @min-[520px]:row-start-1 @min-[520px]:pl-0 @min-[820px]:grid-cols-2",
        className,
      )}
    >
      <Timestamp label="Created" value={file.created_at} />
      <Timestamp label="Modified" value={file.modified_at} />
    </span>
  );
}
