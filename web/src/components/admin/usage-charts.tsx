import { useId, useState } from "react";
import { Input } from "@/components/ui/input";
import { NativeSelect } from "@/components/ui/native-select";
import { locale, useMessages } from "@/i18n";
import { dateEpoch, utcDate } from "@/lib/usage-dates";
import { cn } from "@/lib/utils";
import type { TokenUsageDay } from "@/types/admin";

const count = (day: TokenUsageDay) => BigInt(day.usage.total_tokens);
const format = (value: string) => BigInt(value).toLocaleString(locale());
const colors = ["bg-muted", "bg-primary/20", "bg-primary/40", "bg-primary/70", "bg-primary"];

export function DailyUsageChart({ days, partial }: { days: TokenUsageDay[]; partial: boolean }) {
  const t = useMessages();

  const id = useId();
  const [inspected, setInspected] = useState(-1);
  if (!days.length) return null;
  const selected = Math.min(inspected < 0 ? days.length - 1 : inspected, days.length - 1);
  const day = days[selected];
  // biome-ignore lint/complexity/useMathMinMax: Math.max cannot preserve bigint counters.
  const maximum = days.reduce((max, item) => (count(item) > max ? count(item) : max), 1n);
  const x = (index: number) => (days.length === 1 ? 500 : (index * 1000) / (days.length - 1));
  const y = (value: bigint) => 180 - Number((value * 16000n) / maximum) / 100;
  const input = days.map((item, index) => `${x(index)},${y(BigInt(item.usage.input_tokens))}`);
  const total = days.map((item, index) => `${x(index)},${y(count(item))}`);
  if (days.length === 1 && day) {
    input.splice(
      0,
      1,
      `0,${y(BigInt(day.usage.input_tokens))}`,
      `1000,${y(BigInt(day.usage.input_tokens))}`,
    );
    total.splice(0, 1, `0,${y(count(day))}`, `1000,${y(count(day))}`);
  }
  const area = (points: string[]) => `M0,180 L${points.join(" L")} L1000,180 Z`;
  return (
    <figure className="mb-5 rounded-xl border border-border p-4" aria-labelledby={id}>
      <div className="mb-3 flex flex-wrap items-center justify-between gap-2">
        <figcaption id={id} className="text-sm font-medium">
          {t("admin.dailyTokenUsage")}
          {partial && " · partial"}
        </figcaption>
        <span className="text-xs text-muted-foreground">
          {days[0]?.date} – {days.at(-1)?.date} · UTC
        </span>
      </div>
      <div className="flex items-center gap-4 text-caption text-muted-foreground">
        <span className="flex items-center gap-1.5">
          <span className="size-2 rounded-full bg-primary" />
          {t("common.input")}
        </span>
        <span className="flex items-center gap-1.5">
          <span className="size-2 rounded-full bg-chart-output" />
          {t("common.output")}
        </span>
        <span className="ml-auto">
          {t("common.peak")}{" "}
          {maximum === 1n && days.every((item) => count(item) === 0n)
            ? "0"
            : maximum.toLocaleString(locale())}{" "}
          {t("common.tokens")}
        </span>
      </div>
      <svg
        role="img"
        aria-label={t("admin.dailyInputAndOutputTokenTrend")}
        viewBox="0 0 1000 200"
        preserveAspectRatio="none"
        className="mt-2 h-44 w-full overflow-visible"
        onPointerMove={(event) => {
          const bounds = event.currentTarget.getBoundingClientRect();
          if (bounds.width)
            setInspected(
              Math.round(
                Math.max(0, Math.min(1, (event.clientX - bounds.left) / bounds.width)) *
                  (days.length - 1),
              ),
            );
        }}
      >
        <title>{t("admin.dailyTokenConsumptionUseTheDateSliderBelow")}</title>
        {[20, 100, 180].map((line) => (
          <line
            key={line}
            x1="0"
            x2="1000"
            y1={line}
            y2={line}
            stroke="var(--border)"
            strokeDasharray="3 5"
          />
        ))}
        <path d={area(total)} fill="var(--chart-output)" fillOpacity="0.65" />
        <path d={area(input)} fill="var(--primary)" fillOpacity="0.7" />
        <polyline
          points={total.join(" ")}
          fill="none"
          stroke="var(--primary)"
          strokeWidth="1.5"
          vectorEffect="non-scaling-stroke"
        />
        <line
          x1={x(selected)}
          x2={x(selected)}
          y1="12"
          y2="180"
          stroke="var(--muted-foreground)"
          strokeDasharray="3 4"
        />
      </svg>
      <Input
        aria-label={t("admin.inspectDailyTokenUsage")}
        type="range"
        min="0"
        max={days.length - 1}
        value={selected}
        aria-valuetext={
          day ? `${day.date}: ${format(day.usage.total_tokens)} ${t("common.tokens")}` : ""
        }
        onChange={(event) => setInspected(Number(event.target.value))}
        className="mb-2 h-1 w-full accent-primary"
      />
      {day && (
        <p className="flex flex-wrap gap-x-4 gap-y-1 text-xs tabular-nums text-muted-foreground">
          <span className="font-medium text-foreground">{day.date}</span>
          <span>
            {format(day.usage.total_tokens)} {t("common.total")}
          </span>
          <span>
            {format(day.usage.input_tokens)} {t("common.inputLabel")}
          </span>
          <span>
            {format(day.usage.output_tokens)} {t("common.outputLabel")}
          </span>
        </p>
      )}
    </figure>
  );
}

export function UsageHeatmap({
  days,
  year,
  partial,
  selectedDate,
  onYearChange,
  onSelectDay,
}: {
  days: TokenUsageDay[];
  year: number;
  partial: boolean;
  selectedDate: string;
  onYearChange: (year: number) => void;
  onSelectDay: (date: string) => void;
}) {
  const t = useMessages();

  const id = useId();
  const [inspected, setInspected] = useState(-1);
  const [focused, setFocused] = useState(-1);
  const today = utcDate(new Date());
  const currentYear = Number(today.slice(0, 4));
  const firstWeekday = days[0] ? new Date(dateEpoch(days[0].date)).getUTCDay() : 0;
  // biome-ignore lint/complexity/useMathMinMax: Math.max cannot preserve bigint counters.
  const maximum = days.reduce((max, item) => (count(item) > max ? count(item) : max), 1n);
  const lastAvailable = days.reduce(
    (latest, day, index) => (day.date <= today ? index : latest),
    -1,
  );
  const focusIndex = Math.min(focused < 0 ? lastAvailable : focused, lastAvailable);
  const day = days[Math.min(inspected < 0 ? lastAvailable : inspected, days.length - 1)];
  const months = days.flatMap((item, index) =>
    item.date.endsWith("-01")
      ? [
          {
            index,
            label: new Date(dateEpoch(item.date)).toLocaleDateString(locale(), {
              month: "short",
              timeZone: "UTC",
            }),
          },
        ]
      : [],
  );
  return (
    <section className="mb-6 rounded-xl border border-border p-4" aria-labelledby={id}>
      <div className="mb-3 flex flex-wrap items-center justify-between gap-2">
        <h3 id={id} className="text-sm font-medium">
          {t("admin.usageActivity")}
          {partial && " · partial"}
        </h3>
        <NativeSelect
          aria-label={t("common.activityYear")}
          value={year}
          onChange={(event) => {
            setInspected(-1);
            setFocused(-1);
            onYearChange(Number(event.target.value));
          }}
          density="compact"
        >
          {Array.from({ length: currentYear - 1969 }, (_, index) => currentYear - index).map(
            (value) => (
              <option key={value} value={value}>
                {value}
              </option>
            ),
          )}
        </NativeSelect>
      </div>
      <div className="overflow-x-auto pb-2">
        <div className="min-w-max">
          <div className="relative mb-1 ml-7 h-4 text-caption text-muted-foreground">
            {months.map((month) => (
              <span
                key={month.index}
                className="absolute"
                style={{ left: Math.floor((firstWeekday + month.index) / 7) * 15 }}
              >
                {month.label}
              </span>
            ))}
          </div>
          <div className="flex gap-2">
            <div className="grid grid-rows-7 gap-[3px] text-caption leading-3 text-muted-foreground">
              <span />
              <span>{t("common.mon")}</span>
              <span />
              <span>{t("common.wed")}</span>
              <span />
              <span>{t("common.fri")}</span>
              <span />
            </div>
            <div className="grid grid-flow-col auto-cols-[12px] grid-rows-[repeat(7,12px)] gap-[3px]">
              {[
                t("common.sun"),
                t("common.mon"),
                t("common.tue"),
                t("common.wed"),
                t("common.thu"),
                t("common.fri"),
                t("common.sat"),
              ]
                .slice(0, firstWeekday)
                .map((weekday) => (
                  <span key={weekday} aria-hidden="true" />
                ))}
              {days.map((item, index) => {
                const value = count(item);
                const level = value > 0n ? Number((value * 3n) / maximum) + 1 : 0;
                const label = `${item.date}: ${format(item.usage.total_tokens)} ${t("common.tokens")}`;
                return (
                  <button
                    key={item.date}
                    type="button"
                    data-day-index={index}
                    title={label}
                    aria-label={label}
                    aria-pressed={selectedDate === item.date}
                    disabled={item.date > today}
                    tabIndex={index === focusIndex ? 0 : -1}
                    className={cn(
                      "size-3 rounded-[3px] border border-foreground/5 outline-none disabled:opacity-30 focus-visible:ring-2 focus-visible:ring-primary focus-visible:ring-offset-1",
                      colors[level],
                      selectedDate === item.date && "ring-2 ring-primary ring-offset-1",
                    )}
                    onPointerEnter={() => setInspected(index)}
                    onFocus={() => {
                      setInspected(index);
                      setFocused(index);
                    }}
                    onClick={() => onSelectDay(item.date)}
                    onKeyDown={(event) => {
                      const changes: Record<string, number> = {
                        ArrowLeft: -7,
                        ArrowRight: 7,
                        ArrowUp: -1,
                        ArrowDown: 1,
                      };
                      const change = changes[event.key];
                      if (change === undefined && event.key !== "Home" && event.key !== "End")
                        return;
                      event.preventDefault();
                      const next = Math.max(
                        0,
                        Math.min(
                          lastAvailable,
                          event.key === "Home"
                            ? 0
                            : event.key === "End"
                              ? lastAvailable
                              : index + (change ?? 0),
                        ),
                      );
                      event.currentTarget.parentElement
                        ?.querySelector<HTMLButtonElement>(`[data-day-index="${next}"]`)
                        ?.focus();
                    }}
                  />
                );
              })}
            </div>
          </div>
        </div>
      </div>
      <div className="mt-2 flex flex-wrap items-center justify-between gap-2 text-caption text-muted-foreground">
        <p className="tabular-nums">
          {day
            ? `${day.date} · ${format(day.usage.total_tokens)} ${t("common.tokens")}`
            : t("admin.noRecordedActivity")}{" "}
          · UTC
        </p>
        <span className="flex items-center gap-1">
          {t("common.less")}
          {colors.map((color) => (
            <span
              key={color}
              className={cn("size-3 rounded-[3px] border border-foreground/5", color)}
            />
          ))}
          {t("common.more")}
        </span>
      </div>
      <p className="mt-2 text-caption text-muted-foreground">
        {t("admin.clickADayToFilterUsageEachSquare")}
      </p>
    </section>
  );
}
