import { useQuery } from "@tanstack/react-query";
import { useId } from "react";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { api } from "@/lib/api";
import type { CanvasGeneration } from "@/lib/canvas-creative";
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
    invalidSize,
    invalidDuration,
    estimated,
  } = resultSettings(model, modality, settings, follow);
  const count = settings?.count ?? 1;
  return (
    <fieldset disabled={disabled} className="min-w-0 space-y-3 text-caption">
      <label htmlFor={`${fieldId}-model`} className="block text-muted-foreground">
        Model
        <CanvasSelect
          id={`${fieldId}-model`}
          aria-label="Generation model"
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
            } = settings ?? {};
            onChange({
              ...(modality === "video" ? { ...rest, size: _size, duration: _duration } : rest),
              model_key: value || undefined,
            });
          }}
          className="mt-1"
          title={model?.model}
          options={[
            ...(!choices.length ? [{ value: "", label: "Configured default" }] : []),
            ...(unavailable
              ? [{ value: "__unavailable__", label: "Choose a configured model", disabled: true }]
              : []),
            ...choices.map((choice) => ({
              value: choice.key,
              label: `${choice.key || "Default model"}${!choice.configured ? " (not configured)" : ""}`,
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
          The saved model is no longer a configured option. Choose a model before running.
        </p>
      )}
      {(invalidSize || invalidDuration) && (
        <p role="status" className="text-destructive">
          Saved settings are not supported by this model.{" "}
          <Button
            size="inline"
            variant="link"
            type="button"
            className="underline"
            onClick={() => onChange({ ...settings, size: undefined, duration: undefined })}
          >
            Use recommended settings
          </Button>
        </p>
      )}
      {inspectorFields &&
      modality === "video" &&
      !invalidSize &&
      sizes.length > 0 &&
      sizes.length <= 3 ? (
        <fieldset className="min-w-0">
          <legend className="mb-1 text-muted-foreground">Video quality</legend>
          <div className="flex gap-1 rounded-lg bg-muted p-1">
            {[
              { value: "", label: defaultFormat ? `Auto · ${defaultFormat.value}` : "Auto" },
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
            {modality === "image" ? "Image format" : "Video quality"}
            <CanvasSelect
              id={`${fieldId}-size`}
              aria-label="Generation size"
              value={
                invalidSize ? "__unavailable__" : defaultSizeAlias ? "" : (settings?.size ?? "")
              }
              disabled={disabled}
              onValueChange={(value) => onChange({ ...settings, size: value || undefined })}
              className="mt-1"
              options={[
                {
                  value: "",
                  label: defaultFormat
                    ? `Model default · ${outputSizeLabel(defaultFormat.value)}`
                    : "Model default",
                },
                ...(invalidSize
                  ? [
                      {
                        value: "__unavailable__",
                        label: "Choose a supported format",
                        disabled: true,
                      },
                    ]
                  : []),
                ...sizes,
              ]}
            />
            {modality === "image" && (
              <span className="mt-1 block">
                Square for posts, wide for screens, portrait for mobile.
              </span>
            )}
          </label>
        )
      )}
      {modality === "image" && (
        <details>
          <CanvasSummary>Style and seed (optional)</CanvasSummary>
          <div className="mt-2 space-y-2">
            <label className="block text-muted-foreground">
              Style direction
              <Input
                density="compact"
                aria-label="Generation style"
                maxLength={2000}
                value={settings?.style ?? ""}
                onChange={(event) =>
                  onChange({ ...settings, style: event.target.value || undefined })
                }
                className="mt-1"
              />
            </label>
            <label className="block text-muted-foreground">
              Seed
              <Input
                density="compact"
                aria-label="Generation seed"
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
                The selected adapter does not support seeds.{" "}
                {settings?.seed !== undefined && (
                  <Button
                    size="inline"
                    variant="link"
                    type="button"
                    className="underline"
                    onClick={() => onChange({ ...settings, seed: undefined })}
                  >
                    Clear seed
                  </Button>
                )}
              </p>
            )}
          </div>
        </details>
      )}
      {inspectorFields ? (
        <div className="flex items-center justify-between text-muted-foreground">
          Results
          <div className="flex items-center gap-2 rounded-md border border-border text-foreground">
            {[-1, 1].map((delta) => (
              <Button
                type="button"
                variant="ghost"
                size="icon-xs"
                className={delta > 0 ? "order-last" : ""}
                key={delta}
                disabled={disabled || count + delta < 1 || count + delta > 8}
                aria-label={delta < 0 ? "Fewer results" : "More results"}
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
          Number of results
          <CanvasSelect
            id={`${fieldId}-count`}
            aria-label="Generation variant count"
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
              label: count === 1 ? "1 result (recommended)" : `${count} alternative results`,
            }))}
          />
        </label>
      )}{" "}
      {(modality === "video" || modality === "audio") &&
        durations.length > 0 &&
        !follow?.fields.some((f) => f.label === "Generation duration") && (
          <label htmlFor={`${fieldId}-duration`} className="block text-muted-foreground">
            {controls?.duration_mode === "target" ? "Target length" : "Video length"}
            <CanvasSelect
              id={`${fieldId}-duration`}
              aria-label="Generation duration"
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
                      ? "Automatic - follow the script"
                      : `Model default · ${controls?.default_duration} seconds`,
                },
                ...(invalidDuration
                  ? [
                      {
                        value: "__unavailable__",
                        label: "Choose a supported length",
                        disabled: true,
                      },
                    ]
                  : []),
                ...(!invalidDuration && settings?.duration && !durations.includes(settings.duration)
                  ? [
                      {
                        value: String(settings.duration),
                        label: `${settings.duration} seconds (saved)`,
                      },
                    ]
                  : []),
                ...durations.map((seconds) => ({
                  value: String(seconds),
                  label:
                    seconds < 60
                      ? `${seconds} seconds`
                      : `${seconds / 60} minute${seconds > 60 ? "s" : ""}`,
                })),
              ]}
            />
            <span className="mt-1 block">
              {controls?.duration_mode === "target"
                ? "Approximate length, guided by the script. Final length may vary."
                : `This model supports ${controls?.min_duration}-${controls?.max_duration} seconds.`}
            </span>
          </label>
        )}
      {!inspectorFields && (
        <p className="text-muted-foreground">
          More results take longer and use more credits.{" "}
          {estimated && model
            ? `Estimated media cost: ${((model.estimated_cost as number) * estimated).toFixed(4)} configured cost units / about ${Math.ceil((model.estimated_credits ?? 0) * estimated)} credits. Excludes agent reasoning and retries.`
            : "Each result is a separate generation."}
        </p>
      )}
      {models.isError && (
        <p role="status" className="text-muted-foreground">
          Model options could not be loaded. Retry loading the configured options before choosing a
          model.
          <Button
            size="inline"
            variant="link"
            type="button"
            className="ml-1 underline"
            onClick={() => void models.refetch()}
          >
            Retry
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
    invalidSize,
    invalidDuration,
    estimated,
  };
}
