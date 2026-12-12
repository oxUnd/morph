import { useQuery } from "@tanstack/react-query";
import { api } from "@/lib/api";
import type { CanvasGeneration } from "@/lib/canvas-creative";

export function CanvasCreativeSettings({
  sessionId,
  modality,
  settings,
  onChange,
  disabled = false,
  server = false,
  basic = true,
}: {
  sessionId: string;
  modality: CanvasGeneration["modality"];
  settings: CanvasGeneration["settings"];
  onChange: (settings: NonNullable<CanvasGeneration["settings"]>) => void;
  disabled?: boolean;
  server?: boolean;
  basic?: boolean;
}) {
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
  const dimensions = /^(\d+)x(\d+)$/i.exec(settings?.size ?? "");
  const units =
    modality === "image" && dimensions
      ? Math.ceil((Number(dimensions[1]) * Number(dimensions[2])) / 1_000_000)
      : modality === "video"
        ? settings?.duration
        : undefined;
  const estimated =
    model && model.estimated_cost !== null && units && model.configured
      ? units * (settings?.count ?? 1)
      : undefined;
  const field = "mt-1 h-7 w-full rounded border border-input bg-background px-2 text-foreground";
  return (
    <fieldset disabled={disabled} className="space-y-2 text-[11px]">
      <label className="block text-muted-foreground">
        Model
        <select
          aria-label="Generation model"
          value={unavailable ? "__unavailable__" : selectedKey}
          disabled={disabled || !server || models.isPending || models.isError}
          onChange={(event) => {
            const { model: _legacy, model_key: _key, ...rest } = settings ?? {};
            onChange({ ...rest, model_key: event.target.value || undefined });
          }}
          className={field}
        >
          {!choices.length && <option value="">Configured default</option>}
          {unavailable && (
            <option value="__unavailable__" disabled>
              Choose a configured model
            </option>
          )}
          {choices.map((choice) => (
            <option key={choice.key} value={choice.key} disabled={!choice.configured}>
              {choice.key || "Configured default"} · {choice.model || "Not configured"}
            </option>
          ))}
        </select>
      </label>
      {unavailable && (
        <p role="status" className="text-destructive">
          The saved model is no longer a configured option. Choose a model before running.
        </p>
      )}
      {model && (
        <p className="text-muted-foreground">
          {model.provider} · {model.adapter || "Default adapter"}
        </p>
      )}
      {basic && (
        <label className="block text-muted-foreground">
          Output size
          <input
            aria-label="Generation size"
            maxLength={80}
            value={settings?.size ?? ""}
            placeholder="Configured default"
            onChange={(event) => onChange({ ...settings, size: event.target.value || undefined })}
            className={field}
          />
        </label>
      )}
      {modality === "image" && (
        <>
          <label className="block text-muted-foreground">
            Style direction
            <input
              aria-label="Generation style"
              maxLength={2000}
              value={settings?.style ?? ""}
              onChange={(event) =>
                onChange({ ...settings, style: event.target.value || undefined })
              }
              className={field}
            />
          </label>
          <label className="block text-muted-foreground">
            Seed
            <input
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
              className={field}
            />
          </label>
          {model && !model.seed && (
            <p className="text-muted-foreground">
              The selected adapter does not support seeds.{" "}
              {settings?.seed !== undefined && (
                <button
                  type="button"
                  className="underline"
                  onClick={() => onChange({ ...settings, seed: undefined })}
                >
                  Clear seed
                </button>
              )}
            </p>
          )}
        </>
      )}
      <label className="block text-muted-foreground">
        Variants
        <input
          aria-label="Generation variant count"
          type="number"
          min={1}
          max={8}
          step={1}
          value={settings?.count ?? 1}
          onChange={(event) =>
            onChange({
              ...settings,
              count: Math.max(1, Math.min(8, Math.trunc(Number(event.target.value) || 1))),
            })
          }
          className={field}
        />
      </label>
      {basic && (modality === "video" || modality === "audio") && (
        <label className="block text-muted-foreground">
          Duration (seconds)
          <input
            aria-label="Generation duration"
            type="number"
            min={1}
            max={120}
            value={settings?.duration ?? ""}
            onChange={(event) =>
              onChange({
                ...settings,
                duration: event.target.value
                  ? Math.max(1, Math.min(120, Number(event.target.value)))
                  : undefined,
              })
            }
            className={field}
          />
        </label>
      )}
      <p className="text-muted-foreground">
        {settings?.count ?? 1} requested variant{(settings?.count ?? 1) === 1 ? "" : "s"}. Provider
        {estimated && model
          ? `media estimate: ${((model.estimated_cost as number) * estimated).toFixed(4)} configured cost units / about ${Math.ceil((model.estimated_credits ?? 0) * estimated)} credits.`
          : "cost estimate needs configured pricing, the configured model, and an explicit pixel size or duration."}{" "}
        Normal quotas and approvals apply. Estimates exclude agent reasoning, retries and provider
        adjustments.
      </p>
      {models.isError && (
        <p role="status" className="text-muted-foreground">
          Model options could not be loaded. Retry loading the configured options before choosing a
          model.
          <button type="button" className="ml-1 underline" onClick={() => void models.refetch()}>
            Retry
          </button>
        </p>
      )}
    </fieldset>
  );
}
