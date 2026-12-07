import { useQuery } from "@tanstack/react-query";
import { CalendarDays, RefreshCw } from "lucide-react";
import { useId, useState } from "react";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { Skeleton } from "@/components/ui/skeleton";
import { api, errorMessage } from "@/lib/api";
import { presetRange, rangeLabel, utcDate, validRange } from "@/lib/usage-dates";
import type { TokenCounts } from "@/types/admin";
import { DailyUsageChart, UsageHeatmap } from "./usage-charts";

const columns: { key: keyof TokenCounts; label: string }[] = [
  { key: "total_tokens", label: "Total tokens" },
  { key: "input_tokens", label: "Input tokens" },
  { key: "output_tokens", label: "Output tokens" },
];
const cell = "px-4 py-3 text-right align-middle tabular-nums";
const tokens = (value: string) => BigInt(value).toLocaleString();

export function TokenUsagePanel() {
  const id = useId();
  const [offset, setOffset] = useState(0);
  const [preset, setPreset] = useState("30");
  const [filter, setFilter] = useState(() => ({
    ...presetRange("30"),
    year: new Date().getUTCFullYear(),
  }));
  const [draft, setDraft] = useState({ from: filter.from, to: filter.to });
  const [rangeError, setRangeError] = useState("");
  const today = utcDate(new Date());
  function applyRange(range: { from: string; to: string }) {
    setOffset(0);
    setDraft(range);
    setFilter((current) => ({
      ...current,
      ...range,
      year: range.to ? Number(range.to.slice(0, 4)) : current.year,
    }));
    setRangeError("");
  }
  const query = useQuery({
    queryKey: ["admin-token-usage", offset, filter],
    queryFn: () => api.adminUsage(offset, filter),
    refetchInterval: 30000,
    retry: false,
  });
  const data = query.data;
  return (
    <section aria-label="Token usage">
      <div className="mb-5 flex items-start justify-between gap-4">
        <div>
          <h2 className="text-base font-medium">Token usage</h2>
          <p className="mt-1 text-sm text-muted-foreground">
            Recorded consumption across all accounts · {rangeLabel(filter)}
          </p>
        </div>
        <Button
          size="sm"
          variant="outline"
          disabled={query.isFetching}
          onClick={() => void query.refetch()}
        >
          <RefreshCw />
          Refresh usage
        </Button>
      </div>
      <form
        className="mb-5 flex flex-wrap items-end gap-3"
        onSubmit={(event) => {
          event.preventDefault();
          if (!validRange(draft.from, draft.to) || draft.to > today) {
            setRangeError("Choose a valid range of up to 366 days, ending today or earlier.");
            return;
          }
          setPreset("custom");
          applyRange(draft);
        }}
      >
        <label className="grid gap-1.5 text-xs text-muted-foreground">
          <span className="flex items-center gap-1.5">
            <CalendarDays className="size-3.5" />
            Date range
          </span>
          <select
            className="h-9 rounded-md border border-input bg-background px-2 text-sm text-foreground"
            value={preset}
            onChange={(event) => {
              setPreset(event.target.value);
              if (event.target.value !== "custom") applyRange(presetRange(event.target.value));
            }}
          >
            <option value="7">Last 7 days</option>
            <option value="30">Last 30 days</option>
            <option value="month">This month</option>
            <option value="all">All time</option>
            <option value="custom">Custom</option>
          </select>
        </label>
        <label htmlFor={`${id}-from`} className="grid gap-1.5 text-xs text-muted-foreground">
          From (UTC)
          <Input
            id={`${id}-from`}
            type="date"
            min="1970-01-01"
            max={today}
            value={draft.from}
            onChange={(event) => {
              setPreset("custom");
              setDraft((current) => ({ ...current, from: event.target.value }));
            }}
            className="h-9 w-auto text-sm text-foreground"
          />
        </label>
        <label htmlFor={`${id}-to`} className="grid gap-1.5 text-xs text-muted-foreground">
          To (UTC)
          <Input
            id={`${id}-to`}
            type="date"
            min="1970-01-01"
            max={today}
            value={draft.to}
            onChange={(event) => {
              setPreset("custom");
              setDraft((current) => ({ ...current, to: event.target.value }));
            }}
            className="h-9 w-auto text-sm text-foreground"
          />
        </label>
        <Button
          type="submit"
          variant="outline"
          size="sm"
          className="h-9"
          disabled={query.isFetching}
        >
          Apply dates
        </Button>
      </form>
      {rangeError && (
        <p role="alert" className="mb-4 text-sm text-destructive">
          {rangeError}
        </p>
      )}
      {query.error && (
        <p role="alert" className="mb-4 text-sm text-destructive">
          Could not refresh usage: {errorMessage(query.error)}
        </p>
      )}
      {query.isPending ? (
        <Skeleton className="h-56" />
      ) : (
        data && (
          <>
            {!data.complete && (
              <p
                role="alert"
                className="mb-4 rounded-lg border border-amber-500/30 bg-amber-500/5 p-3 text-sm text-amber-800 dark:text-amber-200"
              >
                Usage is unavailable for {data.unavailable_users}{" "}
                {data.unavailable_users === 1 ? "account" : "accounts"}. Totals include readable
                accounts only. Refresh to try again.
              </p>
            )}
            <dl className="mb-6 grid gap-3 sm:grid-cols-3">
              {columns.map(({ key, label }) => (
                <div key={key} className="rounded-xl border border-border p-4">
                  <dt className="text-xs text-muted-foreground">
                    {label}
                    {!data.complete && " · partial"}
                  </dt>
                  <dd className="mt-2 break-all text-2xl font-medium tabular-nums">
                    {tokens(data.totals[key])}
                  </dd>
                </div>
              ))}
            </dl>
            <DailyUsageChart
              days={data.daily.filter((day) => day.date <= today)}
              partial={!data.complete}
            />
            <UsageHeatmap
              days={data.activity}
              year={data.year}
              partial={!data.complete}
              selectedDate={filter.from === filter.to ? filter.from : ""}
              onYearChange={(year) => {
                setPreset("custom");
                applyRange({
                  from: `${year}-01-01`,
                  to: year === new Date().getUTCFullYear() ? today : `${year}-12-31`,
                });
              }}
              onSelectDay={(date) => {
                setPreset("custom");
                applyRange({ from: date, to: date });
              }}
            />
            <div className="overflow-x-auto rounded-lg border border-border">
              <table className="w-full text-sm">
                <caption className="sr-only">Recorded token consumption by user</caption>
                <thead className="bg-muted/40 text-xs text-muted-foreground">
                  <tr>
                    <th className="px-4 py-3 text-left" scope="col">
                      Account
                    </th>
                    {columns.map(({ key, label }) => (
                      <th key={key} className={cell} scope="col">
                        {label}
                      </th>
                    ))}
                  </tr>
                </thead>
                <tbody>
                  {data.items.map((user) => (
                    <tr key={user.user_id} className="border-t border-border">
                      <th scope="row" className="px-4 py-3 text-left font-normal">
                        <span className="block font-medium">{user.username}</span>
                        <span className="mt-1 block text-xs text-muted-foreground">
                          {user.role === "admin" ? "Administrator" : "User"}
                          {user.disabled && " · Disabled"}
                        </span>
                      </th>
                      {user.usage ? (
                        columns.map(({ key }) => (
                          <td key={key} className={cell}>
                            {tokens(user.usage?.[key] ?? "0")}
                          </td>
                        ))
                      ) : (
                        <td colSpan={3} className={`${cell} text-muted-foreground`}>
                          Usage unavailable
                        </td>
                      )}
                    </tr>
                  ))}
                </tbody>
              </table>
              {!data.items.length && (
                <p className="p-4 text-sm text-muted-foreground">No accounts on this page.</p>
              )}
            </div>
            <div className="mt-4 flex flex-wrap items-center justify-between gap-3 text-xs text-muted-foreground">
              <p>
                {data.user_count} {data.user_count === 1 ? "account" : "accounts"} · Updated{" "}
                {new Date(data.as_of * 1000).toLocaleString()}
              </p>
              {(offset > 0 || data.has_more) && (
                <div className="flex gap-2">
                  <Button
                    size="sm"
                    variant="outline"
                    disabled={!offset || query.isFetching}
                    onClick={() => setOffset(Math.max(0, offset - data.limit))}
                  >
                    Previous users
                  </Button>
                  <Button
                    size="sm"
                    variant="outline"
                    disabled={!data.has_more || query.isFetching}
                    onClick={() => setOffset(offset + data.limit)}
                  >
                    Next users
                  </Button>
                </div>
              )}
            </div>
            <p className="mt-4 text-xs leading-5 text-muted-foreground">
              Input includes cached tokens. Active responses appear after their usage is recorded.
              Updates every 30 seconds while this page is open.
            </p>
          </>
        )
      )}
    </section>
  );
}
