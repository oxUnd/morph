import { useQuery } from "@tanstack/react-query";
import { CalendarDays, RefreshCw } from "lucide-react";
import { useId, useState } from "react";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { NativeSelect } from "@/components/ui/native-select";
import { Skeleton } from "@/components/ui/skeleton";
import { locale, msg, useMessages } from "@/i18n";
import { api, errorMessage } from "@/lib/api";
import { presetRange, rangeLabel, utcDate, validRange } from "@/lib/usage-dates";
import type { TokenCounts } from "@/types/admin";
import { DailyUsageChart, UsageHeatmap } from "./usage-charts";

const columns: { key: keyof TokenCounts; label: string }[] = [
  {
    key: "total_tokens",
    get label() {
      return msg("common.totalTokens");
    },
  },
  {
    key: "input_tokens",
    get label() {
      return msg("common.inputTokens");
    },
  },
  {
    key: "output_tokens",
    get label() {
      return msg("common.outputTokens");
    },
  },
];
const cell = "px-4 py-3 text-right align-middle tabular-nums";
const tokens = (value: string) => BigInt(value).toLocaleString(locale());

export function TokenUsagePanel() {
  const t = useMessages();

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
    <section aria-label={t("common.tokenUsage")}>
      <div className="mb-5 flex items-start justify-between gap-4">
        <div>
          <h2 className="text-base font-medium">{t("common.tokenUsage")}</h2>
          <p className="mt-1 text-sm text-muted-foreground">
            {t("admin.recordedConsumptionAcrossAllAccounts")} {rangeLabel(filter)}
          </p>
        </div>
        <Button
          size="sm"
          variant="outline"
          disabled={query.isFetching}
          onClick={() => void query.refetch()}
        >
          <RefreshCw />
          {t("common.refreshUsage")}
        </Button>
      </div>
      <form
        className="mb-5 flex flex-wrap items-end gap-3"
        onSubmit={(event) => {
          event.preventDefault();
          if (!validRange(draft.from, draft.to) || draft.to > today) {
            setRangeError(t("admin.chooseAValidRangeOfUpTo366"));
            return;
          }
          setPreset("custom");
          applyRange(draft);
        }}
      >
        <label className="grid gap-1.5 text-xs text-muted-foreground">
          <span className="flex items-center gap-1.5">
            <CalendarDays className="size-3.5" />
            {t("common.dateRange")}
          </span>
          <NativeSelect
            value={preset}
            onChange={(event) => {
              setPreset(event.target.value);
              if (event.target.value !== "custom") applyRange(presetRange(event.target.value));
            }}
          >
            <option value="7">{t("common.last7Days")}</option>
            <option value="30">{t("common.last30Days")}</option>
            <option value="month">{t("common.thisMonth")}</option>
            <option value="all">{t("common.allTime")}</option>
            <option value="custom">{t("common.custom")}</option>
          </NativeSelect>
        </label>
        <label htmlFor={`${id}-from`} className="grid gap-1.5 text-xs text-muted-foreground">
          {t("common.fromUTC")}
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
            className="w-auto"
          />
        </label>
        <label htmlFor={`${id}-to`} className="grid gap-1.5 text-xs text-muted-foreground">
          {t("common.toUTC")}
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
            className="w-auto"
          />
        </label>
        <Button type="submit" variant="outline" size="default" disabled={query.isFetching}>
          {t("common.applyDates")}
        </Button>
      </form>
      {rangeError && (
        <p role="alert" className="mb-4 text-sm text-destructive">
          {rangeError}
        </p>
      )}
      {query.error && (
        <p role="alert" className="mb-4 text-sm text-destructive">
          {t("admin.couldNotRefreshUsage")} {errorMessage(query.error)}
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
                className="mb-4 rounded-lg border border-warning/30 bg-warning/5 p-3 text-sm text-warning"
              >
                {t("admin.usageIsUnavailableFor")} {data.unavailable_users}{" "}
                {data.unavailable_users === 1 ? "account" : "accounts"}
                {t("admin.totalsIncludeReadableAccountsOnlyRefreshToTry")}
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
            <div className="relative overflow-x-auto rounded-lg border border-border">
              <table className="w-full text-sm">
                <caption className="sr-only">{t("admin.recordedTokenConsumptionByUser")}</caption>
                <thead className="bg-muted/40 text-xs text-muted-foreground">
                  <tr>
                    <th className="px-4 py-3 text-left" scope="col">
                      {t("common.account")}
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
                          {user.role === "admin" ? t("common.administrator") : t("common.user")}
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
                          {t("admin.usageUnavailable")}
                        </td>
                      )}
                    </tr>
                  ))}
                </tbody>
              </table>
              {!data.items.length && (
                <p className="p-4 text-sm text-muted-foreground">
                  {t("admin.noAccountsOnThisPage")}
                </p>
              )}
            </div>
            <div className="mt-4 flex flex-wrap items-center justify-between gap-3 text-xs text-muted-foreground">
              <p>
                {data.user_count} {data.user_count === 1 ? "account" : "accounts"}{" "}
                {t("common.updated")} {new Date(data.as_of * 1000).toLocaleString(locale())}
              </p>
              {(offset > 0 || data.has_more) && (
                <div className="flex gap-2">
                  <Button
                    size="sm"
                    variant="outline"
                    disabled={!offset || query.isFetching}
                    onClick={() => setOffset(Math.max(0, offset - data.limit))}
                  >
                    {t("admin.previousUsers")}
                  </Button>
                  <Button
                    size="sm"
                    variant="outline"
                    disabled={!data.has_more || query.isFetching}
                    onClick={() => setOffset(offset + data.limit)}
                  >
                    {t("common.nextUsers")}
                  </Button>
                </div>
              )}
            </div>
            <p className="mt-4 text-xs leading-5 text-muted-foreground">
              {t("admin.inputIncludesCachedTokensActiveResponsesAppearAfter")}
            </p>
          </>
        )
      )}
    </section>
  );
}
