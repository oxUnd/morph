import { useQuery } from "@tanstack/react-query";
import { Layers } from "lucide-react";
import { useState } from "react";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { useMessages } from "@/i18n";
import { api, errorMessage } from "@/lib/api";
import type { CanvasDocument, Point } from "@/lib/canvas";
import {
  type CanvasGeneration,
  creativeStep,
  currentVersion,
  versionFile,
} from "@/lib/canvas-creative";
import type { CanvasStore } from "@/lib/canvas-store";
import { createLinked } from "@/lib/canvas-wiring";

import { CanvasMenu } from "./canvas-menu";

type Settings = NonNullable<CanvasGeneration["settings"]>;

export function DepthSettings({
  settings,
  change,
}: {
  settings: Settings;
  change: (next: Settings) => void;
}) {
  const t = useMessages();

  return (
    <div className="space-y-3 text-xs">
      <fieldset className="space-y-1.5">
        <legend>{t("canvas.depthResolution")}</legend>
        <div className="grid grid-cols-2 gap-1 rounded-md bg-muted p-1">
          {["480p", "720p"].map((size) => (
            <Button
              size="xs"
              key={size}
              type="button"
              variant={settings.size === size ? "outline" : "ghost"}
              aria-pressed={settings.size === size}
              onClick={() => change({ ...settings, size })}
            >
              {size}
            </Button>
          ))}
        </div>
      </fieldset>
      <div className="grid grid-cols-2 gap-3">
        <label>
          {t("common.startS")}
          <Input
            density="compact"
            className="mt-1"
            type="number"
            step="any"
            min={0}
            max={86400}
            placeholder="0"
            value={settings.start_time ?? ""}
            onChange={(e) =>
              change({
                ...settings,
                start_time: e.target.value ? Number(e.target.value) : undefined,
              })
            }
          />
        </label>
        <label>
          {t("common.durationS")}
          <Input
            density="compact"
            className="mt-1"
            type="number"
            step="any"
            min={1}
            max={360}
            placeholder={t("common.toEnd")}
            value={settings.duration ?? ""}
            onChange={(e) =>
              change({ ...settings, duration: e.target.value ? Number(e.target.value) : undefined })
            }
          />
        </label>
      </div>
    </div>
  );
}

export function canExtractDepth(document: CanvasDocument, id: string) {
  const item = document.items.find((item) => item.id === id);
  if (!item || item.locked) return false;
  const source =
    item.kind === "generation" ? versionFile(document, currentVersion(document, item)) : item;
  return source?.kind === "file" && source.file.mime.startsWith("video/");
}

export function CanvasDepth({
  store,
  source,
  disabled,
  created,
  report,
  placement,
}: {
  store: CanvasStore;
  source: string;
  disabled: boolean;
  created: (id: string) => void;
  report: (message: string) => void;
  placement?: { point: Point; world: Point; close: () => void };
}) {
  const t = useMessages();

  const [open, setOpen] = useState(!!placement);
  function toggle(next: boolean) {
    setOpen(next);
    if (!next) placement?.close();
  }
  const capability = useQuery({
    queryKey: ["canvas-models", store.sessionId],
    queryFn: () => api.canvasModels(store.sessionId),
    enabled: open,
    retry: false,
    staleTime: 60_000,
  });
  const unavailable = capability.isSuccess && capability.data?.video_depth_available !== true;
  const [settings, setSettings] = useState<Settings>({ operation: "depth", size: "720p" });
  return (
    <CanvasMenu
      label={t("common.videoDepth")}
      open={open}
      onOpenChange={toggle}
      anchor={placement?.point}
      trigger={
        <Button
          size="xs"
          variant="ghost"
          title={t("canvas.extractVideoDepth")}
          aria-label={t("canvas.extractVideoDepth")}
          disabled={disabled}
        >
          <Layers /> {t("common.depth")}
        </Button>
      }
    >
      <form
        className="space-y-4 p-3"
        onSubmit={(event) => {
          event.preventDefault();
          if (disabled || unavailable || capability.isPending || capability.isError) return;
          try {
            const { document, role, serverRuns } = store.getSnapshot();
            if (role !== "owner" || !serverRuns || !canExtractDepth(document, source))
              throw new Error(t("canvas.chooseAnUnlockedVideoOnYourCanvas"));
            const next = placement
              ? createLinked(document, [source], "video", placement.world, [])
              : creativeStep(document, [source], "video", "");
            store.change({
              ...next.document,
              items: next.document.items.map((item) =>
                item.id === next.id && item.kind === "generation"
                  ? {
                      ...item,
                      title: t("common.videoDepth"),
                      prompt: t("canvas.extractAGrayscaleDepthVideoForMotionAnd"),
                      settings,
                    }
                  : item,
              ),
            });
            const error = store.getSnapshot().error;
            if (error) throw new Error(error);
            toggle(false);
            created(next.id);
          } catch (e) {
            report(errorMessage(e));
          }
        }}
      >
        <div>
          <h3 className="text-sm font-medium">{t("canvas.extractVideoDepth")}</h3>
          <p className="mt-1 text-xs leading-5 text-muted-foreground">
            {t("canvas.createASilentGrayscaleMP4WithTheLocal")}
          </p>
        </div>
        {unavailable ? (
          <p role="alert" className="text-xs text-muted-foreground">
            {t("canvas.installOrEnableVidDepthOnTheMorph")}
          </p>
        ) : capability.isError ? (
          <p role="alert" className="text-xs text-destructive">
            {errorMessage(capability.error)}
          </p>
        ) : (
          <DepthSettings settings={settings} change={setSettings} />
        )}
        <Button
          size="sm"
          type="submit"
          className="w-full"
          disabled={disabled || unavailable || capability.isPending || capability.isError}
        >
          {t("common.extractDepth")}
        </Button>
      </form>
    </CanvasMenu>
  );
}
