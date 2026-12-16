import { locale, msg, valueLabel } from "@/i18n";
import type { api } from "./api";
import type { CanvasGeneration } from "./canvas-creative";
import type { ManagedFile, MediaInfo } from "./files";
import { mediaAspectRatio } from "./media-info";

type ModelCatalog = Awaited<ReturnType<typeof api.canvasModels>>["model_catalog"];
export type Settings = NonNullable<CanvasGeneration["settings"]>;

export function withoutImageRatio({ ratio: _ratio, ...settings }: Settings = {}): Settings {
  return settings;
}

type Controls = NonNullable<ModelCatalog["video"][number]["controls"]>;
export type Source = {
  id: string;
  label: string;
  kind: string;
  file?: ManagedFile;
  info?: MediaInfo;
  subject: boolean;
};
type Choice = { value: string; label: string };
type Field = {
  duration: boolean;
  label: string;
  display: string;
  value: string;
  options: Choice[];
  linked: boolean;
  change: (value: string) => Settings;
};
export type Trim = { source: Source; length: number; minimum: number };
function ratioOf(value: string) {
  const [width, height] = value.split(/[:x]/).map(Number);
  return width / height;
}
function nearest(values: string[], target: string) {
  return values
    .filter((v) => Number.isFinite(ratioOf(v)))
    .sort(
      (a, b) =>
        Math.abs(ratioOf(target) / ratioOf(a) - 1) - Math.abs(ratioOf(target) / ratioOf(b) - 1),
    )[0];
}
function clipLimit(
  sources: Source[],
  controls: Controls,
): { error: string; trim?: Trim } | undefined {
  for (const kind of ["video", "audio"] as const) {
    const clips = sources.filter((s) => s.kind === kind && s.file);
    const min = controls[`reference_${kind}_min_seconds`] || 0;
    const max = controls[`reference_${kind}_max_seconds`] || 0;
    const total = controls[`reference_${kind}_total_seconds`] || 0;
    if (!min && !max && !total) continue;
    const sum = clips.reduce((n, s) => n + (s.info?.duration_seconds || 0), 0);
    for (const s of clips) {
      const length = s.info?.duration_seconds;
      if (!length)
        return { error: msg("canvas.cannotReadTheLengthOfCheckTheFile", { 0: s.label }) };
      if (length < min)
        return {
          error: msg("canvas.isSReferenceMustBeAtLeastS", {
            0: s.label,
            1: length,
            2: valueLabel(kind),
            3: min,
          }),
        };
      if (max && length > max)
        return {
          error: msg("canvas.isSReferenceLimitSPerTrimThe", {
            0: s.label,
            1: length,
            2: max,
            3: valueLabel(kind),
          }),
          trim: kind === "video" ? { source: s, length: max, minimum: min } : undefined,
        };
    }
    if (total && sum > total + 0.000001) {
      const source = clips
        .slice()
        .sort((a, b) => (b.info?.duration_seconds ?? 0) - (a.info?.duration_seconds ?? 0))[0];
      const length = Math.floor(((source.info?.duration_seconds ?? 0) - sum + total) * 1000) / 1000;
      return {
        error: msg("canvas.combinedLengthIsSLimitSTrimOr", {
          0: valueLabel(kind),
          1: Number(sum.toFixed(3)),
          2: total,
        }),
        trim:
          kind === "video" && length >= Math.max(1, min)
            ? { source, length, minimum: min }
            : undefined,
      };
    }
  }
}
export function followSettings(
  controls: Controls,
  video: boolean,
  settings: Settings,
  sources: Source[],
) {
  const fields: Field[] = [];
  const clip = video ? clipLimit(sources, controls) : undefined;
  const errors: string[] = [];
  const alternatives: number[] = [];
  const resolved = { ...settings };
  for (const duration of video ? [true, false] : [false]) {
    const key = duration ? "duration" : video ? "ratio" : "size";
    const mode = duration ? "duration_source" : "ratio_source";
    const manual = settings[key];
    const chosen = settings[mode];
    const choices = sources
      .filter((s) => (video && s.kind === "video") || s.kind === (duration ? "audio" : "image"))
      .sort(
        (a, b) =>
          Number(b.kind === "video") - Number(a.kind === "video") ||
          Number(b.subject) - Number(a.subject),
      );
    const supported = duration
      ? controls.durations.map(String)
      : video
        ? (controls.ratios ?? [])
        : controls.sizes.map((item) => item.value);
    if (!choices.length && !chosen && !manual && (!video || !supported.length)) continue;
    const primary = choices[0];
    const selected = chosen ? choices.find((s) => `node:${s.id}` === chosen) : primary;
    const linked = manual === undefined && chosen !== "model" && (!!primary || !!chosen);
    const raw = (s: Source) =>
      duration
        ? s.info?.duration_seconds
          ? String(Math.round(s.info.duration_seconds))
          : ""
        : mediaAspectRatio(s.info ?? {});
    const format = (v: string) =>
      duration
        ? `${v}s`
        : video
          ? v
          : mediaAspectRatio({ width: Number(v.split("x")[0]), height: Number(v.split("x")[1]) }) ||
            v;
    const name = duration ? msg("common.length") : msg("common.ratio");
    const options: Choice[] = [];
    if (primary)
      options.push({ value: "auto", label: msg("canvas.followReference", { 0: primary.label }) });
    for (const s of choices)
      options.push({
        value: `node:${s.id}`,
        label: `${s.label}${raw(s) ? ` · ${format(raw(s))}` : ""}`,
      });
    const fallback = duration
      ? `${controls.default_duration}s`
      : video
        ? msg("common.autoLabel")
        : format(controls.default_size);
    options.push({
      value: "model",
      label: msg("canvas.modelDefaultWithValue", {
        0: fallback && fallback !== "0s" ? ` · ${fallback}` : "",
      }),
    });
    options.push(
      ...supported.map((v) => ({
        value: `set:${v}`,
        label: duration ? msg("common.seconds", { 0: v }) : video ? v : `${format(v)} · ${v}`,
      })),
    );
    const value = manual !== undefined ? `set:${manual}` : chosen || (primary ? "auto" : "model");
    let display =
      manual !== undefined
        ? format(String(manual))
        : fallback === "0s"
          ? msg("common.default")
          : fallback || msg("common.default");
    if (
      manual !== undefined &&
      !supported.includes(String(manual)) &&
      !(key === "size" && manual === "2k" && controls.default_size === "2048x2048")
    )
      errors.push(msg("canvas.unsupportedChooseAnotherValueOrModel", { 0: name }));
    if (linked) {
      display = msg("common.pending");
      if (!selected) {
        errors.push(msg("canvas.linkedSourceRemovedChooseAnotherReference", { 0: name }));
        display = msg("common.missing");
      } else if (selected.file) {
        const target = raw(selected);
        const match = duration ? supported.find((v) => v === target) : nearest(supported, target);
        display = target ? format(target) : msg("common.unknown");
        if (!target)
          errors.push(msg("canvas.cannotReadFromChooseAValue", { 0: name, 1: selected.label }));
        else if (video && !duration && !supported.length) display = fallback;
        else if (
          !match ||
          (!duration && !video && Math.abs(ratioOf(target) / ratioOf(match) - 1) > 0.0300001)
        ) {
          if (duration) {
            const below = supported.filter((v) => Number(v) < Number(target)).at(-1);
            const above = supported.find((v) => Number(v) > Number(target));
            if (below) alternatives.push(Number(below));
            if (above) alternatives.push(Number(above));
          }
          const nearby = duration
            ? new Intl.ListFormat(locale(), { type: "disjunction" }).format(
                alternatives.map((v) => msg("common.shortSeconds", { s: v })),
              )
            : match
              ? format(match)
              : "";
          errors.push(
            msg("canvas.isUnavailableForThisModel", {
              0: display,
              1: nearby
                ? msg("canvas.chooseOrChangeModel", { 0: nearby })
                : msg("canvas.chooseModelDefaultOrChangeModel"),
            }),
          );
        } else {
          display = format(match);
          if (duration) resolved.duration = Number(match);
          else if (video) resolved.ratio = match;
          else resolved.size = match;
        }
      }
    }
    if (!options.some((o) => o.value === value)) options.unshift({ value, label: display });
    fields.push({
      duration,
      label: duration ? msg("canvas.generationDuration") : msg("canvas.generationAspectRatio"),
      linked,
      display,
      value,
      options,
      change: (next) => ({
        ...(video ? settings : withoutImageRatio(settings)),
        [key]: next.startsWith("set:")
          ? duration
            ? Number(next.slice(4))
            : next.slice(4)
          : undefined,
        [mode]: next === "model" || next.startsWith("node:") ? next : undefined,
      }),
    });
  }
  return {
    resolved,
    fields,
    alternatives: clip ? [] : alternatives,
    error: clip?.error || errors[0],
    trim: clip?.trim,
  };
}

export function remapSources(
  settings: Settings | undefined,
  lookup: (id: string) => string | undefined,
) {
  if (!settings) return;
  const next = { ...settings };
  for (const key of ["duration_source", "ratio_source"] as const) {
    const mode = settings[key];
    if (!mode?.startsWith("node:")) continue;
    const id = lookup(mode.slice(5));
    if (id) next[key] = `node:${id}`;
  }
  return next;
}
