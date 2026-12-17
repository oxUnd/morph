import { transformFromContainRect } from "@elah/core";
import {
  type Clip,
  useEditor,
  usePlaybackStore,
  useSelectionStore,
  useTracksStore,
} from "@elah/editor";
import {
  Film,
  Image as ImageIcon,
  LayoutGrid,
  List,
  Music2,
  Plus,
  RotateCcw,
  Search,
} from "lucide-react";
import { useRef, useState } from "react";
import { FileThumbnail } from "@/components/files/file-thumbnail";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { NativeSelect } from "@/components/ui/native-select";
import { Textarea } from "@/components/ui/textarea";
import { useMessages } from "@/i18n";
import { errorMessage } from "@/lib/api";
import { type CutSource, mediaType } from "@/lib/canvas-cut";
import type { CutMedia } from "@/lib/cut-media";
import { type CutAsset, cutFps, cutRatio, insertCutMedia, stageFor } from "@/lib/cut-project";
import { fileKey, type ManagedFile } from "@/lib/files";
import { cn } from "@/lib/utils";
import { type MediaDrag, selectPart, timecode } from "./cut-timeline";

function useSelectedPart() {
  const ids = useSelectionStore((s) => s.selectedClipIds);
  return useTracksStore((s) =>
    ids.size === 1
      ? Object.values(s.clips)
          .flat()
          .find((c) => ids.has(c.id))
      : undefined,
  );
}

function Tab({ active, label, choose }: { active: boolean; label: string; choose: () => void }) {
  return (
    <Button
      variant="ghost"
      size="compact"
      aria-pressed={active}
      onClick={choose}
      className="relative h-full rounded-none px-0 text-sm text-muted-foreground hover:bg-transparent hover:text-primary aria-pressed:font-semibold aria-pressed:text-primary aria-pressed:after:absolute aria-pressed:after:inset-x-0 aria-pressed:after:bottom-0 aria-pressed:after:h-0.5 aria-pressed:after:bg-primary"
    >
      {label}
    </Button>
  );
}

function Captions({ onInspect }: { onInspect: () => void }) {
  const t = useMessages();
  const clips = useTracksStore((s) => s.clips);
  const selected = useSelectedPart();
  const captions = Object.values(clips)
    .flat()
    .filter((c) => c.type === "text")
    .sort((a, b) => a.startFrame - b.startFrame);
  return (
    <div className="min-h-0 overflow-y-auto p-3 text-xs">
      {!captions.length && <p className="text-muted-foreground leading-5">{t("cut.noCaptions")}</p>}
      {captions.map((c) => (
        <Button
          key={c.id}
          variant={selected === c ? "secondary" : "ghost"}
          className="h-auto w-full flex-col items-start gap-1 whitespace-pre-wrap break-all px-2 py-2 text-left text-xs"
          onClick={() => {
            selectPart(c);
            onInspect();
          }}
        >
          <span className="font-mono text-caption text-muted-foreground">
            {timecode(c.startFrame)}
          </span>
          {c.content || t("cut.caption")}
        </Button>
      ))}
    </div>
  );
}

export function CutLibrary({
  media,
  session,
  library,
  upload,
  report,
  drag,
  onInspect,
}: {
  media: CutMedia;
  session: string;
  library: CutSource[];
  upload: (file: File) => Promise<ManagedFile>;
  report: (error: string) => void;
  drag: MediaDrag;
  onInspect: () => void;
}) {
  const t = useMessages();
  const { engine } = useEditor();
  const input = useRef<HTMLInputElement>(null);
  const [busy, setBusy] = useState(false);
  const [captions, setCaptions] = useState(false);
  const [grid, setGrid] = useState(true);
  const [search, setSearch] = useState<string>();
  const selected = useSelectedPart();
  const selectedFile = media.assets.find((a) => a.id === selected?.assetId)?.file;
  const [files, setFiles] = useState<CutSource[]>(() => [
    ...new Map(
      [...media.assets.map((a) => a.file), ...library].map((f) => [fileKey(f), f]),
    ).values(),
  ]);
  const tracks = useTracksStore((s) => s.tracks).filter(
    (tr) => !tr.locked && !tr.disabled && tr.kind !== "elements",
  );
  const active = useSelectionStore((s) => s.activeTrackId);
  const target = tracks.find((tr) => tr.id === active);
  async function add(
    source: ManagedFile | File,
    trackId?: string,
    frame = usePlaybackStore.getState().currentFrame,
  ) {
    if (busy) return;
    setBusy(true);
    report("");
    try {
      const file = source instanceof File ? await upload(source) : source;
      if (source instanceof File) setFiles((old) => [file, ...old]);
      const kind = mediaType(file) === "audio" ? "audio" : "video";
      const track = trackId
        ? engine.getTrack(trackId)
        : target?.kind === kind
          ? target
          : tracks.find((tr) => tr.kind === kind);
      if (!track) throw new Error(t("cut.trackUnavailable"));
      const asset =
        media.assets.find((a) => fileKey(a.file) === fileKey(file)) ?? (await media.load(file));
      const current = engine.getTrack(track.id);
      if (!current) throw new Error(t("cut.trackUnavailable"));
      engine.batch(() => selectPart(insertCutMedia(engine, asset, current, frame)));
    } catch (error) {
      report(errorMessage(error));
    } finally {
      setBusy(false);
    }
  }
  const query = search?.trim().toLocaleLowerCase();
  const matches = query
    ? files.filter((f) => [f.label, f.name].some((v) => v?.toLocaleLowerCase().includes(query)))
    : files;
  return (
    <>
      <div className="@container/library flex h-12 shrink-0 items-center gap-1 border-b px-3">
        <div className="mr-auto flex h-full gap-3">
          <Tab active={!captions} label={t("cut.library")} choose={() => setCaptions(false)} />
          <Tab active={captions} label={t("cut.subtitles")} choose={() => setCaptions(true)} />
        </div>
        {!captions && (
          <>
            <Button
              size="icon-compact"
              variant="ghost"
              aria-pressed={search !== undefined}
              aria-label={t("cut.search")}
              title={t("cut.search")}
              onClick={() => setSearch(search === undefined ? "" : undefined)}
            >
              <Search />
            </Button>
            <Button
              size="icon-compact"
              variant="ghost"
              aria-label={t(grid ? "cut.list" : "cut.grid")}
              title={t(grid ? "cut.list" : "cut.grid")}
              onClick={() => setGrid(!grid)}
            >
              {grid ? <List /> : <LayoutGrid />}
            </Button>
            <Input
              ref={input}
              type="file"
              hidden
              accept="video/*,audio/*,image/*"
              onChange={(e) => {
                const file = e.target.files?.[0];
                e.target.value = "";
                if (file) void add(file);
              }}
            />

            <Button
              size="compact"
              variant="outline"
              disabled={busy}
              aria-label={t("cut.import")}
              title={t("cut.import")}
              onClick={() => input.current?.click()}
            >
              <Plus />
              <span className="hidden @min-[240px]/library:inline">{t("cut.import")}</span>
            </Button>
          </>
        )}
      </div>
      {captions ? (
        <Captions onInspect={onInspect} />
      ) : (
        <>
          {search !== undefined && (
            <div className="px-3 pt-3">
              <Input
                type="search"
                density="compact"
                value={search}
                placeholder={t("cut.search")}
                aria-label={t("cut.search")}
                onChange={(e) => setSearch(e.target.value)}
              />
            </div>
          )}
          <div className="min-h-0 flex-1 overflow-y-auto p-3">
            {!matches.length && (
              <p className="text-xs leading-5 text-muted-foreground">
                {query ? t("cut.noMatches") : t("cut.libraryHint")}
              </p>
            )}
            <div className={grid ? "grid grid-cols-2 gap-x-3 gap-y-4" : "space-y-2"}>
              {matches.map((file) => {
                const Icon =
                  mediaType(file) === "video"
                    ? Film
                    : mediaType(file) === "audio"
                      ? Music2
                      : ImageIcon;
                const current = selectedFile && fileKey(selectedFile) === fileKey(file);
                return (
                  <button
                    type="button"
                    key={fileKey(file)}
                    title={t("cut.insert", { 0: file.label || file.name })}
                    aria-label={t("cut.insert", { 0: file.name })}
                    disabled={busy}
                    draggable={!busy}
                    onDragStart={(event) => {
                      event.dataTransfer.effectAllowed = "copy";
                      event.dataTransfer.setData("application/x-morph-cut", "media");
                      drag.current = {
                        kind: mediaType(file) === "audio" ? "audio" : "video",
                        insert: (track, frame) => void add(file, track, frame),
                      };
                    }}
                    onDragEnd={() => {
                      drag.current = null;
                    }}
                    onClick={() => void add(file)}
                    className={cn(
                      "group min-w-0 w-full text-left text-xs transition-colors hover:text-primary disabled:opacity-60",
                      grid ? "block" : "flex items-center gap-2",
                    )}
                  >
                    <FileThumbnail
                      sessionId={session}
                      file={file}
                      showVideoBadge="duration"
                      className={cn(
                        "shrink-0 rounded-md [&_img]:object-cover group-hover:ring-2 group-hover:ring-primary/50",
                        grid ? "aspect-[3/2] h-auto w-full" : "h-10 w-14",
                        current && "ring-2 ring-primary",
                      )}
                    />
                    <span className={cn("flex min-w-0 items-center gap-1.5", grid && "mt-2")}>
                      <Icon className="size-3.5 shrink-0 text-muted-foreground" />
                      <span className="truncate">{file.label || file.name}</span>
                    </span>
                  </button>
                );
              })}
            </div>
          </div>
          <div className="border-t px-3 py-2" title={t("cut.libraryHint")}>
            {busy ? (
              <span className="text-xs text-muted-foreground">{t("cut.loading")}</span>
            ) : (
              <NativeSelect
                density="compact"
                className="w-full border-border"
                aria-label={t("cut.target")}
                value={target?.id ?? ""}
                onChange={(e) =>
                  useSelectionStore.getState().setActiveTrack(e.target.value || null)
                }
              >
                <option value="">{t("cut.autoTrack")}</option>
                {tracks.map((tr) => (
                  <option key={tr.id} value={tr.id}>
                    {tr.name}
                  </option>
                ))}
              </NativeSelect>
            )}
          </div>
        </>
      )}
    </>
  );
}

function FrameField({
  label,
  value,
  min = 0,
  change,
}: {
  label: string;
  value: number;
  min?: number;
  change: (n: number) => void;
}) {
  return (
    <label className="space-y-1 text-caption text-muted-foreground">
      {label}
      <Input
        className="border-border"
        type="number"
        density="compact"
        min={min}
        step={1 / cutFps}
        key={value}
        defaultValue={value / cutFps}
        onKeyDown={(e) => {
          if (e.key === "Enter") e.currentTarget.blur();
        }}
        onBlur={(e) => {
          const field = e.currentTarget;
          const frames = Math.round(field.valueAsNumber * cutFps);
          if (
            Number.isFinite(frames) &&
            frames >= min * cutFps &&
            frames < 86400 * cutFps &&
            frames !== value
          )
            change(frames);
          field.value = String(value / cutFps);
        }}
      />
    </label>
  );
}
function Slider({
  label,
  min = 0,
  max = 100,
  value,
  unit = "%",
  change,
}: {
  label: string;
  min?: number;
  max?: number;
  value: number;
  unit?: string;
  change: (n: number) => void;
}) {
  const { engine } = useEditor();
  const finish = () => engine.commitInteraction();
  return (
    <label className="flex items-center gap-2 text-xs">
      <span className="w-12 shrink-0 text-muted-foreground">{label}</span>
      <Input
        type="range"
        min={min}
        max={max}
        className="min-w-0 flex-1"
        style={{
          backgroundSize: `${Math.min(100, Math.max(0, (100 * (value - min)) / (max - min)))}% 4px, 100% 4px`,
        }}
        aria-label={label}
        value={Math.round(value)}
        onChange={(e) => change(e.target.valueAsNumber)}
        onPointerUp={finish}
        onPointerCancel={finish}
        onKeyUp={finish}
        onBlur={finish}
      />
      <span className="w-12 shrink-0 rounded bg-muted py-1 text-center font-mono text-caption tabular-nums">
        {Math.round(value)}
        {unit}
      </span>
    </label>
  );
}

function SectionHeader({ label, reset }: { label: string; reset: () => void }) {
  const t = useMessages();
  return (
    <div className="flex items-center justify-between font-semibold">
      {label}
      <Button
        size="icon-xs"
        variant="ghost"
        title={t("cut.reset")}
        aria-label={t("cut.reset")}
        onClick={reset}
      >
        <RotateCcw />
      </Button>
    </div>
  );
}

export function CutInspector({ media }: { media: CutMedia }) {
  const part = useSelectedPart();
  return <Inspector key={part?.id} part={part} media={media} />;
}

function fitTransform(
  asset: CutAsset | undefined,
  part: Clip | undefined,
  stage: { width: number; height: number },
) {
  return transformFromContainRect(
    (asset?.width || stage.width) * (part?.crop?.width ?? 1),
    (asset?.height || stage.height) * (part?.crop?.height ?? 1),
    stage.width,
    stage.height,
  );
}

function Inspector({ media, part }: { media: CutMedia; part?: Clip }) {
  const t = useMessages();
  const { engine } = useEditor();
  const stage = useTracksStore((s) => s.stage);
  const tracks = useTracksStore((s) => s.tracks);
  const [tab, setTab] = useState<"picture" | "grade" | "sound">(
    part?.type === "audio" ? "sound" : "picture",
  );
  const asset = media.assets.find((a) => a.id === part?.assetId);
  const visual = part?.type === "video" || part?.type === "image";
  const fit = fitTransform(asset, part, stage);
  const locked = part?.locked || tracks.some((tr) => tr.id === part?.trackId && tr.locked);
  const transform = part?.transform ?? fit;
  const grade = part?.effects?.[0];
  const params = { exposure: 0, contrast: 1, saturation: 1, ...grade?.params };
  function preview(patch: Partial<Clip>) {
    if (part) engine.previewClip(part.id, part.trackId, patch);
  }
  function move(patch: Partial<typeof transform>) {
    preview({ transform: { ...transform, ...patch }, transformModel: "v2" });
  }
  function adjust(key: keyof typeof params, n: number) {
    preview({
      effects: [
        {
          id: grade?.id ?? crypto.randomUUID(),
          kind: "colorGrade",
          params: { ...params, [key]: n / 100 },
        },
      ],
    });
  }
  const original = stageFor(media.assets.find((a) => a.width));
  const sizes = [
    ...new Set([
      `${original.width}x${original.height}`,
      `${stage.width}x${stage.height}`,
      "1920x1080",
      "1080x1920",
      "1080x1080",
      "1440x1080",
    ]),
  ];
  function update(patch: Partial<Clip>) {
    if (part) engine.updateClip(part.id, part.trackId, patch);
  }

  const stageSettings = (
    <div className="space-y-2 border-t py-4 first:border-t-0">
      <p className="font-medium">{t("cut.ratio")}</p>
      <NativeSelect
        className="w-full border-border"
        density="compact"
        aria-label={t("cut.ratio")}
        value={`${stage.width}x${stage.height}`}
        onChange={(e) => {
          const [w, h] = e.target.value.split("x").map(Number);
          const scale = Math.min(w, h) / Math.min(stage.width, stage.height);
          engine.batch(() => {
            engine.setStage(w, h);
            for (const c of Object.values(engine.getProject().clips).flat()) {
              if ((c.type === "image" || c.type === "video") && c.transform) {
                const source = media.assets.find((a) => a.id === c.assetId);
                const prev = fitTransform(source, c, stage);
                const next = fitTransform(source, c, { width: w, height: h });
                engine.updateClip(c.id, c.trackId, {
                  transform: {
                    ...c.transform,
                    scale: (c.transform.scale * next.scale) / prev.scale,
                  },
                });
                continue;
              }
              if (c.type !== "text" || !c.fontSize || scale === 1) continue;
              const fontSize = Math.min(512, Math.max(8, Math.round(c.fontSize * scale)));
              engine.updateClip(c.id, c.trackId, {
                fontSize,
                textOutline: c.textOutline && {
                  ...c.textOutline,
                  width: Math.max(1, fontSize / 18),
                },
              });
            }
          });
        }}
      >
        {sizes.map((size) => {
          const [width, height] = size.split("x").map(Number);
          return (
            <option key={size} value={size}>
              {cutRatio({ width, height })} · {width} × {height}
            </option>
          );
        })}
      </NativeSelect>

      {!part && <p className="text-muted-foreground leading-5">{t("cut.selectHint")}</p>}
    </div>
  );
  return (
    <>
      <div className="flex h-12 shrink-0 items-center gap-5 border-b px-4">
        {part?.type !== "audio" && (
          <Tab
            label={t(part?.type === "text" ? "cut.subtitles" : "cut.picture")}
            active={tab === "picture"}
            choose={() => setTab("picture")}
          />
        )}
        {visual && (
          <Tab label={t("cut.grade")} active={tab === "grade"} choose={() => setTab("grade")} />
        )}
        {(part?.type === "audio" || part?.embeddedAudio) && (
          <Tab
            label={t("cut.audioTrack")}
            active={tab === "sound"}
            choose={() => setTab("sound")}
          />
        )}
      </div>
      <div className="min-h-0 flex-1 overflow-y-auto px-4 text-xs">
        {part && (
          <fieldset disabled={locked} className="min-w-0 divide-y disabled:opacity-60">
            {visual && tab === "picture" && (
              <div className="space-y-3 py-4">
                <SectionHeader
                  label={t("cut.transform")}
                  reset={() =>
                    update({ transform: undefined, transformModel: undefined, crop: undefined })
                  }
                />
                <Slider
                  label={t("cut.scale")}
                  min={1}
                  max={300}
                  value={(100 * transform.scale) / fit.scale}
                  change={(n) => move({ scale: (fit.scale * n) / 100 })}
                />
                <Slider
                  label={t("cut.x")}
                  min={-100}
                  value={100 * (transform.x - 0.5)}
                  change={(n) => move({ x: n / 100 + 0.5 })}
                />
                <Slider
                  label={t("cut.y")}
                  min={-100}
                  value={100 * (transform.y - 0.5)}
                  change={(n) => move({ y: n / 100 + 0.5 })}
                />
                <Slider
                  label={t("cut.rotation")}
                  min={-180}
                  max={180}
                  unit="°"
                  value={(180 * transform.rotation) / Math.PI}
                  change={(n) => move({ rotation: (n * Math.PI) / 180 })}
                />
              </div>
            )}
            {tab === "grade" && (
              <div className="space-y-3 py-4">
                <SectionHeader label={t("cut.grade")} reset={() => update({ effects: [] })} />
                <Slider
                  label={t("cut.exposure")}
                  min={-200}
                  max={200}
                  value={params.exposure * 100}
                  unit=""
                  change={(n) => adjust("exposure", n)}
                />
                <Slider
                  label={t("cut.contrast")}
                  max={200}
                  value={params.contrast * 100}
                  change={(n) => adjust("contrast", n)}
                />
                <Slider
                  label={t("cut.saturation")}
                  max={200}
                  value={params.saturation * 100}
                  change={(n) => adjust("saturation", n)}
                />
              </div>
            )}
            {tab === "sound" && (
              <div className="space-y-3 py-4">
                <SectionHeader
                  label={part.type === "audio" ? t("cut.audioTrack") : t("cut.originalAudio")}
                  reset={() => update({ volume: 1 })}
                />
                <Slider
                  label={t("cut.volume")}
                  max={200}
                  value={100 * (part.volume ?? 1)}
                  change={(n) => preview({ volume: n / 100 })}
                />
              </div>
            )}
            {part.type === "text" && (
              <div className="space-y-3 py-4">
                <Textarea
                  aria-label={t("cut.caption")}
                  maxLength={4096}
                  value={part.content ?? ""}
                  onChange={(e) =>
                    update({
                      content: e.target.value,
                      name: e.target.value.slice(0, 64) || t("cut.caption"),
                    })
                  }
                />

                <label className="flex items-center justify-between text-muted-foreground">
                  {t("cut.color")}
                  <Input
                    density="compact"
                    type="color"
                    aria-label={t("cut.color")}
                    className="max-w-14"
                    value={part.color ?? "#ffffff"}
                    onChange={(e) => update({ color: e.target.value })}
                  />
                </label>
                <Slider
                  label={t("cut.fontSize")}
                  min={8}
                  max={Math.max(100, Math.round(stage.height / 6))}
                  value={part.fontSize ?? 40}
                  unit="px"
                  change={(fontSize) => preview({ fontSize })}
                />
              </div>
            )}
          </fieldset>
        )}
        {stageSettings}
        {part && (
          <fieldset disabled={locked} className="min-w-0 divide-y border-t disabled:opacity-60">
            {tab === "picture" && (
              <div className="space-y-3 py-4">
                <Slider
                  label={t("cut.opacity")}
                  value={(part.opacity ?? 1) * 100}
                  change={(n) => preview({ opacity: n / 100 })}
                />
              </div>
            )}
            <div className="space-y-3 py-4">
              <div className="grid grid-cols-2 gap-2">
                <FrameField
                  label={t("cut.start")}
                  value={part.startFrame}
                  change={(n) => engine.moveClip(part.id, part.trackId, part.trackId, n)}
                />
                <FrameField
                  label={t("cut.duration")}
                  min={1 / cutFps}
                  value={part.durationFrames}
                  change={(n) => engine.trimClip(part.id, part.trackId, part.startFrame, n)}
                />
              </div>
              {part.type === "video" && (
                <label className="block space-y-1 text-caption text-muted-foreground">
                  {t("cut.speed")}
                  <NativeSelect
                    density="compact"
                    className="w-full border-border"
                    value={part.speed ?? 1}
                    onChange={(e) =>
                      engine.setClipSpeed(part.id, part.trackId, Number(e.target.value))
                    }
                  >
                    {[0.5, 1, 1.5, 2, 4].map((speed) => (
                      <option value={speed} key={speed}>
                        {speed}×
                      </option>
                    ))}
                  </NativeSelect>
                </label>
              )}
            </div>
          </fieldset>
        )}
      </div>
    </>
  );
}
