import { useQuery } from "@tanstack/react-query";
import { useId } from "react";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { quantity, useMessages } from "@/i18n";
import { api } from "@/lib/api";
import type { CanvasGeneration } from "@/lib/canvas-creative";
import { withoutImageRatio } from "@/lib/canvas-follow";
import { CanvasSummary } from "./canvas-fields";
import type { Follow } from "./canvas-follow";
import type { ModelCatalog } from "./canvas-reference-limits";
import { CanvasSelect } from "./canvas-select";

export function outputSizeLabel(size: string) {
  return size.replace(/^(\d+)x(\d+)$/, "$1 × $2");
}

export function CanvasCreativeSettings({
  sessionId,
  modality,
  settings,
  follow,
  onChange,
  disabled = false,
  inspectorFields,
  server = false,
}: {
  sessionId: string;
  modality: CanvasGeneration["modality"];
  settings: CanvasGeneration["settings"];
  follow?: Follow;
  onChange: (settings: NonNullable<CanvasGeneration["settings"]>) => void;
  disabled?: boolean;
  inspectorFields?: React.ReactNode;
  server?: boolean;
}) {
  const t = useMessages();

  const fieldId = useId();
  const models = useQuery({
    queryKey: ["canvas-models", sessionId],
    queryFn: () => api.canvasModels(sessionId),
    enabled: server,
    staleTime: 60_000,
    retry: false,
  });
  const choices = models.data?.model_catalog?.[modality] ?? [];
  const selectedKey = settings?.model_key ?? "";
  const legacy = settings?.model !== undefined;
  const model = legacy ? undefined : choices.find((item) => item.key === selectedKey);
  const unavailable = legacy || (!!models.data && !model?.configured);
  const {
    controls,
    sizes,
    durations,
    defaultFormat,
    defaultSizeAlias,
    invalidRatio,
    invalidSize,
    invalidDuration,
    estimated,
  } = resultSettings(model, modality, settings, follow);
  const formatSettings = modality === "image" ? withoutImageRatio(settings) : settings;
  const count = settings?.count ?? 1;
  return (
    <fieldset disabled={disabled} className="min-w-0 space-y-3 text-caption">
      <label htmlFor={`${fieldId}-model`} className="block text-muted-foreground">
        {t("common.model")}
        <CanvasSelect
          id={`${fieldId}-model`}
          aria-label={t("canvas.generationModel")}
          aria-describedby={model ? `${fieldId}-model-detail` : undefined}
          value={unavailable ? "__unavailable__" : selectedKey}
          disabled={disabled || !server || models.isPending || models.isError}
          onValueChange={(value) => {
            const {
              model: _legacy,
              model_key: _key,
              size: _size,
              duration: _duration,
              ...rest
            } = formatSettings ?? {};
            onChange({
              ...(modality === "video" ? { ...rest, size: _size, duration: _duration } : rest),
              model_key: value || undefined,
            });
          }}
          className="mt-1"
          title={model?.model}
          options={[
            ...(!choices.length ? [{ value: "", label: t("canvas.configuredDefault") }] : []),
            ...(unavailable
              ? [
                  {
                    value: "__unavailable__",
                    label: t("canvas.chooseAConfiguredModel"),
                    disabled: true,
                  },
                ]
              : []),
            ...choices.map((choice) => ({
              value: choice.key,
              label: `${choice.key || t("common.defaultModel")}${!choice.configured ? t("canvas.notConfigured") : ""}`,
              disabled: !choice.configured,
            })),
          ]}
        />
        {model && (
          <span
            id={`${fieldId}-model-detail`}
            className="mt-1 block text-caption [overflow-wrap:anywhere]"
          >
            {model.model} · {model.provider}
          </span>
        )}
      </label>
      {inspectorFields}
      {unavailable && (
        <p role="status" className="text-destructive">
          {t("canvas.theSavedModelIsNoLongerAConfigured")}
        </p>
      )}
      {invalidRatio && !invalidSize && !invalidDuration && (
        <p role="status" className="text-destructive">
          {t("canvas.imageRatioConflict", { 0: settings?.ratio ?? "" })}{" "}
          <Button
            size="inline"
            variant="link"
            type="button"
            className="underline"
            onClick={() => onChange(withoutImageRatio(settings))}
          >
            {t("canvas.removeImageRatio")}
          </Button>
        </p>
      )}
      {(invalidSize || invalidDuration) && (
        <p role="status" className="text-destructive">
          {t("canvas.savedSettingsAreNotSupportedByThisModel")}{" "}
          <Button
            size="inline"
            variant="link"
            type="button"
            className="underline"
            onClick={() => onChange({ ...formatSettings, size: undefined, duration: undefined })}
          >
            {t("canvas.useRecommendedSettings")}
          </Button>
        </p>
      )}
      {inspectorFields &&
      modality === "video" &&
      !invalidSize &&
      sizes.length > 0 &&
      sizes.length <= 3 ? (
        <fieldset className="min-w-0">
          <legend className="mb-1 text-muted-foreground">{t("common.videoQuality")}</legend>
          <div className="flex gap-1 rounded-lg bg-muted p-1">
            {[
              {
                value: "",
                label: defaultFormat
                  ? t("common.auto", { 0: defaultFormat.value })
                  : t("common.autoLabel"),
              },
              ...sizes,
            ].map((size) => (
              <button
                type="button"
                key={size.value}
                aria-pressed={(settings?.size ?? "") === size.value}
                title={size.label}
                className="min-w-0 flex-1 truncate rounded-md px-1 py-1.5 text-muted-foreground hover:text-foreground aria-pressed:bg-card aria-pressed:font-medium aria-pressed:text-primary aria-pressed:shadow-sm"
                onClick={() => onChange({ ...settings, size: size.value || undefined })}
              >
                {size.value || size.label}
              </button>
            ))}
          </div>
        </fieldset>
      ) : (
        (modality === "image" || modality === "video") &&
        sizes.length > 0 &&
        !(modality === "image" && follow?.fields.length) && (
          <label htmlFor={`${fieldId}-size`} className="block text-muted-foreground">
            {modality === "image" ? t("common.imageFormat") : t("common.videoQuality")}
            <CanvasSelect
              id={`${fieldId}-size`}
              aria-label={t("canvas.generationSize")}
              value={
                invalidSize ? "__unavailable__" : defaultSizeAlias ? "" : (settings?.size ?? "")
              }
              disabled={disabled}
              onValueChange={(value) => onChange({ ...formatSettings, size: value || undefined })}
              className="mt-1"
              options={[
                {
                  value: "",
                  label: defaultFormat
                    ? t("canvas.modelDefault", { 0: outputSizeLabel(defaultFormat.value) })
                    : t("common.modelDefault"),
                },
                ...(invalidSize
                  ? [
                      {
                        value: "__unavailable__",
                        label: t("canvas.chooseASupportedFormat"),
                        disabled: true,
                      },
                    ]
                  : []),
                ...sizes,
              ]}
            />
            {modality === "image" && (
              <span className="mt-1 block">
                {t("canvas.squareForPostsWideForScreensPortraitFor")}
              </span>
            )}
          </label>
        )
      )}
      {modality === "image" && (
        <details>
          <CanvasSummary>{t("canvas.styleAndSeedOptional")}</CanvasSummary>
          <div className="mt-2 space-y-2">
            <label className="block text-muted-foreground">
              {t("canvas.styleDirection")}
              <Input
                density="compact"
                aria-label={t("canvas.generationStyle")}
                maxLength={2000}
                value={settings?.style ?? ""}
                onChange={(event) =>
                  onChange({ ...settings, style: event.target.value || undefined })
                }
                className="mt-1"
              />
            </label>
            <label className="block text-muted-foreground">
              {t("common.seed")}
              <Input
                density="compact"
                aria-label={t("canvas.generationSeed")}
                type="number"
                min={0}
                max={2147483647}
                step={1}
                disabled={disabled || (!!model && !model.seed)}
                value={settings?.seed ?? ""}
                onChange={(event) =>
                  onChange({
                    ...settings,
                    seed: event.target.value
                      ? Math.max(0, Math.min(2147483647, Math.trunc(Number(event.target.value))))
                      : undefined,
                  })
                }
                className="mt-1"
              />
            </label>
            {model && !model.seed && (
              <p className="text-muted-foreground">
                {t("canvas.theSelectedAdapterDoesNotSupportSeeds")}{" "}
                {settings?.seed !== undefined && (
                  <Button
                    size="inline"
                    variant="link"
                    type="button"
                    className="underline"
                    onClick={() => onChange({ ...settings, seed: undefined })}
                  >
                    {t("common.clearSeed")}
                  </Button>
                )}
              </p>
            )}
          </div>
        </details>
      )}
      {inspectorFields ? (
        <div className="flex items-center justify-between text-muted-foreground">
          {t("common.resultsLabelText")}
          <div className="flex items-center gap-2 rounded-md border border-border text-foreground">
            {[-1, 1].map((delta) => (
              <Button
                type="button"
                variant="ghost"
                size="icon-xs"
                className={delta > 0 ? "order-last" : ""}
                key={delta}
                disabled={disabled || count + delta < 1 || count + delta > 8}
                aria-label={delta < 0 ? t("common.fewerResults") : t("common.moreResults")}
                onClick={() => onChange({ ...settings, count: count + delta })}
              >
                {delta < 0 ? "−" : "+"}
              </Button>
            ))}
            <output className="w-4 text-center tabular-nums">{count}</output>
          </div>
        </div>
      ) : (
        <label htmlFor={`${fieldId}-count`} className="block text-muted-foreground">
          {t("canvas.numberOfResults")}
          <CanvasSelect
            id={`${fieldId}-count`}
            aria-label={t("canvas.generationVariantCount")}
            value={settings?.count ?? 1}
            disabled={disabled}
            onValueChange={(value) =>
              onChange({
                ...settings,
                count: Math.max(1, Math.min(8, Math.trunc(Number(value) || 1))),
              })
            }
            className="mt-1"
            options={[1, 2, 3, 4, 5, 6, 7, 8].map((count) => ({
              value: String(count),
              label:
                count === 1
                  ? "1 result (recommended)"
                  : t("canvas.alternativeResults", { 0: count }),
            }))}
          />
        </label>
      )}{" "}
      {(modality === "video" || modality === "audio") &&
        durations.length > 0 &&
        !follow?.fields.some((f) => f.duration) && (
          <label htmlFor={`${fieldId}-duration`} className="block text-muted-foreground">
            {controls?.duration_mode === "target"
              ? t("common.targetLength")
              : t("common.videoLength")}
            <CanvasSelect
              id={`${fieldId}-duration`}
              aria-label={t("canvas.generationDuration")}
              value={invalidDuration ? "__unavailable__" : (settings?.duration ?? "")}
              disabled={disabled}
              onValueChange={(value) =>
                onChange({
                  ...settings,
                  duration: value ? Number(value) : undefined,
                })
              }
              className="mt-1"
              options={[
                {
                  value: "",
                  label:
                    controls?.duration_mode === "target"
                      ? t("canvas.automaticFollowTheScript")
                      : t("canvas.modelDefaultSeconds", { 0: controls?.default_duration }),
                },
                ...(invalidDuration
                  ? [
                      {
                        value: "__unavailable__",
                        label: t("canvas.chooseASupportedLength"),
                        disabled: true,
                      },
                    ]
                  : []),
                ...(!invalidDuration && settings?.duration && !durations.includes(settings.duration)
                  ? [
                      {
                        value: String(settings.duration),
                        label: t("canvas.secondsSaved", { 0: settings.duration }),
                      },
                    ]
                  : []),
                ...durations.map((seconds) => ({
                  value: String(seconds),
                  label:
                    seconds < 60
                      ? t("common.seconds", { 0: seconds })
                      : quantity("canvas.minutes", seconds / 60),
                })),
              ]}
            />
            <span className="mt-1 block">
              {controls?.duration_mode === "target"
                ? t("canvas.approximateLengthGuidedByTheScriptFinalLength")
                : t("canvas.thisModelSupportsSeconds", {
                    0: controls?.min_duration,
                    1: controls?.max_duration,
                  })}
            </span>
          </label>
        )}
      {!inspectorFields && (
        <p className="text-muted-foreground">
          {t("canvas.moreResultsTakeLongerAndUseMoreCredits")}{" "}
          {estimated && model
            ? t("canvas.estimatedMediaCostConfiguredCostUnitsAboutCredits", {
                0: ((model.estimated_cost as number) * estimated).toFixed(4),
                1: Math.ceil((model.estimated_credits ?? 0) * estimated),
              })
            : t("canvas.eachResultIsASeparateGeneration")}
        </p>
      )}
      {models.isError && (
        <p role="status" className="text-muted-foreground">
          {t("canvas.modelOptionsCouldNotBeLoadedRetryLoading")}
          <Button
            size="inline"
            variant="link"
            type="button"
            className="ml-1 underline"
            onClick={() => void models.refetch()}
          >
            {t("common.retry")}
          </Button>
        </p>
      )}
    </fieldset>
  );
}
export function resultSettings(
  model: ModelCatalog["image"][number] | undefined,
  modality: CanvasGeneration["modality"],
  settings: CanvasGeneration["settings"],
  follow?: Follow,
) {
  const controls = model?.controls;
  const sizes = controls?.sizes ?? [];
  const durations = controls?.durations ?? [];
  const defaultFormat = sizes.find((item) => item.value === controls?.default_size);
  const defaultSizeAlias = settings?.size === "2k" && controls?.default_size === "2048x2048";
  const invalidRatio = modality === "image" && !!settings?.ratio;
  const invalidSize =
    !!controls &&
    !!settings?.size &&
    !defaultSizeAlias &&
    !sizes.some((item) => item.value === settings.size);
  const invalidDuration =
    !!controls &&
    settings?.duration !== undefined &&
    (!controls ||
      controls.duration_mode === "none" ||
      settings.duration < controls.min_duration ||
      settings.duration > controls.max_duration ||
      (controls.duration_mode === "exact" && !Number.isInteger(settings.duration)));
  const dimensions = /^(\d+)x(\d+)$/i.exec(
    follow?.resolved.size ?? settings?.size ?? controls?.default_size ?? "",
  );
  const units =
    modality === "image" && dimensions
      ? Math.ceil((Number(dimensions[1]) * Number(dimensions[2])) / 1_000_000)
      : modality === "video"
        ? (follow?.resolved.duration ?? settings?.duration ?? controls?.default_duration)
        : undefined;
  const estimated =
    model &&
    model.estimated_cost !== null &&
    units &&
    model.configured &&
    !invalidRatio &&
    !invalidSize &&
    !follow?.pending &&
    !follow?.error &&
    !invalidDuration
      ? units * (settings?.count ?? 1)
      : undefined;

  return {
    controls,
    sizes,
    durations,
    defaultFormat,
    defaultSizeAlias,
    invalidRatio,
    invalidSize,
    invalidDuration,
    estimated,
  };
}
