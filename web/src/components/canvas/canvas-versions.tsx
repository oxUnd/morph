import * as Dialog from "@radix-ui/react-dialog";
import { ArrowLeftRight, Check, Columns2, Flag, FolderOpen, History } from "lucide-react";
import { useState } from "react";
import { MediaPreview } from "@/components/files/media-preview";
import { Markdown } from "@/components/markdown";
import { Button } from "@/components/ui/button";
import { CloseButton } from "@/components/ui/close-button";
import { useManagedFile } from "@/hooks/use-managed-file";
import { locale, useMessages, valueLabel } from "@/i18n";
import { errorMessage } from "@/lib/api";
import type { CanvasDocument } from "@/lib/canvas";
import {
  type CanvasFileItem,
  type CanvasGeneration,
  type CanvasVersion,
  chooseVersion,
  generationVersions,
  versionFile,
} from "@/lib/canvas-creative";
import type { CanvasStore } from "@/lib/canvas-store";
import { useFileManager } from "@/lib/file-context";
import { isHeif, PREVIEW_MAX_BYTES } from "@/lib/files";
import { cn } from "@/lib/utils";
import { CanvasComparison } from "./canvas-comparison";
import { CanvasSummary } from "./canvas-fields";
import { CanvasSelect } from "./canvas-select";

function VersionMedia({
  sessionId,
  item,
  compact = false,
}: {
  sessionId: string;
  item: CanvasFileItem;
  compact?: boolean;
}) {
  const t = useMessages();

  const manager = useFileManager();
  const { metadata, content, objectUrl, streamUrl } = useManagedFile(sessionId, item.file, {
    canvasFile: manager?.canvasOnly ? { itemId: item.id, file: item.file } : undefined,
  });
  const [failed, setFailed] = useState("");
  const url = streamUrl || objectUrl;
  const file = metadata.data;
  if (metadata.isError || content.isError || (url && failed === url))
    return (
      <p role="alert" className="p-4 text-xs text-destructive">
        {metadata.isError || content.isError
          ? errorMessage(metadata.error ?? content.error)
          : t("canvas.thisBrowserCouldNotPreviewThisResultOpen")}
      </p>
    );
  if (
    file &&
    !streamUrl &&
    file.size_bytes > PREVIEW_MAX_BYTES &&
    (!isHeif(file) || manager?.canvasOnly)
  )
    return (
      <p className="p-4 text-sm text-muted-foreground">
        {t("canvas.thisResultExceedsThePreviewLimitOpenIt")}
      </p>
    );
  if (!file || !url)
    return (
      <p role="status" className="p-4 text-sm text-muted-foreground">
        {t("canvas.loadingResult")}
      </p>
    );
  if (compact && (isHeif(file) || file.mime.startsWith("image/")))
    return (
      <img
        src={url}
        alt={file.name}
        className="block h-auto max-h-[32dvh] w-full object-contain"
        onError={() => setFailed(url)}
      />
    );
  return (
    <MediaPreview
      name={file.name}
      mime={isHeif(file) && !manager?.canvasOnly ? "image/jpeg" : file.mime}
      url={url}
      onError={() => setFailed(url)}
      compact={compact}
    />
  );
}

export function CanvasVersionPreview({
  sessionId,
  document,
  version,
  compact = false,
}: {
  sessionId: string;
  document: CanvasDocument;
  version?: CanvasVersion;
  compact?: boolean;
}) {
  const t = useMessages();

  const file = versionFile(document, version);
  return (
    <div
      className={`relative min-w-0 overflow-auto bg-muted/30 ${compact ? (file && !file.file.mime.startsWith("image/") ? "h-44 shrink-0" : "min-h-20 shrink-0") : "min-h-40 flex-1"}`}
    >
      {file ? (
        <VersionMedia key={file.id} sessionId={sessionId} item={file} compact={compact} />
      ) : version?.text !== undefined ? (
        <Markdown
          className="canvas-markdown max-h-[min(40dvh,24rem)] overflow-auto overscroll-contain p-3 text-detail! leading-relaxed! [overflow-wrap:anywhere]"
          content={version.text}
        />
      ) : (
        <p className="p-4 text-sm text-muted-foreground">
          {t("canvas.thisResultIsUnavailableRestoreTheReferencedOutput")}
        </p>
      )}
    </div>
  );
}

export function CanvasVersionReview({
  store,
  node,
  inspector = false,
  compact = false,
  busy = false,
}: {
  store: CanvasStore;
  node: CanvasGeneration;
  inspector?: boolean;
  compact?: boolean;
  busy?: boolean;
}) {
  const t = useMessages();

  const [open, setOpen] = useState(false);
  const document = store.getSnapshot().document;
  const versions = generationVersions(document, node);
  const [left, setLeft] = useState("");
  const [right, setRight] = useState("");
  const [error, setError] = useState("");
  const rightVersion = versions.find((version) => version.id === right) ?? versions.at(-1);
  const leftVersion =
    versions.find((version) => version.id === left && version !== rightVersion) ??
    versions.find((version) => version !== rightVersion);
  const options = versions.map((version, index) => ({
    value: version.id,
    label: [
      t("common.version", { 0: index + 1 }),
      version.id === node.final_version && t("common.final"),
      version.id === node.active_version && t("common.current"),
    ]
      .filter(Boolean)
      .join(" · "),
  }));
  function swap() {
    if (!leftVersion || !rightVersion) return;
    setLeft(rightVersion.id);
    setRight(leftVersion.id);
  }
  const leftFile = versionFile(document, leftVersion);
  const rightFile = versionFile(document, rightVersion);
  const synchronized =
    !!leftFile &&
    !!rightFile &&
    ((leftFile.file.mime.startsWith("image/") && rightFile.file.mime.startsWith("image/")) ||
      (/^(video|audio)\//.test(leftFile.file.mime) &&
        leftFile.file.mime.split("/")[0] === rightFile.file.mime.split("/")[0]));
  const manager = useFileManager();
  const readonly =
    busy || store.getSnapshot().role === "viewer" || node.locked || node.status === "running";
  function select(id: string, final = false) {
    try {
      store.change(chooseVersion(document, node.id, id, final));
      setError("");
    } catch (failure) {
      setError(errorMessage(failure));
    }
  }
  return (
    <Dialog.Root
      modal
      open={open}
      onOpenChange={(value) => {
        if (value) {
          setError("");
          const current = versions.findIndex((version) => version.id === node.active_version);
          setLeft(
            (current > 0
              ? versions[current - 1]
              : current === 0
                ? versions.at(-1)
                : (versions.at(-2) ?? versions.at(-1))
            )?.id ?? "",
          );
          setRight(versions[current]?.id ?? versions.at(-1)?.id ?? "");
        }
        setOpen(value);
      }}
    >
      <Dialog.Trigger asChild>
        <Button
          size={compact ? "icon-xs" : "xs"}
          variant="ghost"
          disabled={!versions.length}
          aria-label={
            inspector
              ? t("canvas.reviewSavedResults")
              : t("canvas.reviewVersions", { 0: valueLabel(node.modality) })
          }
          title={
            versions.length === 1
              ? t("canvas.reviewVersion")
              : t("canvas.reviewVersions", { 0: versions.length })
          }
        >
          {versions.length === 1 ? <History /> : <Columns2 />}
          {inspector
            ? versions.length > 1
              ? t("common.compare")
              : t("common.review")
            : !compact &&
              (versions.length === 1 ? "1 version" : t("canvas.versions", { 0: versions.length }))}
        </Button>
      </Dialog.Trigger>
      <Dialog.Portal>
        <Dialog.Overlay data-canvas-control className="fixed inset-0 z-[70] bg-black/25" />
        <Dialog.Content
          data-canvas-control
          aria-describedby={undefined}
          className={cn(
            "fixed top-1/2 left-1/2 z-[75] flex max-h-[calc(100dvh-1.5rem)] w-[calc(100vw-1.5rem)] -translate-x-1/2 -translate-y-1/2 flex-col overflow-hidden rounded-xl border border-border bg-popover text-popover-foreground shadow-xl outline-none",
            leftVersion ? "max-w-[46rem]" : "max-w-lg",
          )}
        >
          <header className="flex shrink-0 items-center gap-2 border-b border-border px-3 py-2">
            {leftVersion ? (
              <Columns2 aria-hidden className="size-4 text-primary" />
            ) : (
              <History aria-hidden className="size-4 text-primary" />
            )}
            <Dialog.Title className="text-sm font-semibold">
              {leftVersion ? t("canvas.compareVersions") : t("canvas.versionDetails")}
            </Dialog.Title>
            <span className="truncate rounded-md bg-muted px-1.5 py-0.5 text-caption font-medium text-muted-foreground">
              {leftVersion ? versions.length : options[0]?.label}
            </span>
            <Dialog.Close asChild>
              <CloseButton
                className="ml-auto"
                size="icon-xs"
                aria-label={t("canvas.closeVersionReview")}
              />
            </Dialog.Close>
          </header>
          <div className="min-h-0 overflow-y-auto overscroll-contain">
            {leftVersion && rightVersion && (
              <div className="grid grid-cols-[1fr_auto_1fr] items-center gap-2 px-3 py-2">
                <CanvasSelect
                  aria-label={t("common.leftVersion")}
                  options={options}
                  value={leftVersion.id}
                  onValueChange={(id) => (id === rightVersion.id ? swap() : setLeft(id))}
                />
                <Button
                  variant="ghost"
                  size="icon-xs"
                  onClick={swap}
                  aria-label={t("common.swapVersions")}
                  title={t("common.swapVersions")}
                >
                  <ArrowLeftRight />
                </Button>
                <CanvasSelect
                  aria-label={t("common.rightVersion")}
                  options={options}
                  value={rightVersion.id}
                  onValueChange={(id) => (id === leftVersion.id ? swap() : setRight(id))}
                />
              </div>
            )}
            {synchronized && leftFile && rightFile && (
              <CanvasComparison
                key={`${leftFile.id}:${rightFile.id}`}
                sessionId={store.sessionId}
                left={leftFile}
                right={rightFile}
              />
            )}
            <div
              className={cn(
                "grid",
                leftVersion && "divide-y divide-border sm:grid-cols-2 sm:divide-x sm:divide-y-0",
              )}
            >
              {[
                { side: t("common.left"), version: leftVersion },
                { side: t("common.right"), version: rightVersion },
              ].map(({ side, version }) => {
                if (!version) return null;
                const { id } = version;
                const file = versionFile(document, version);
                const available = !version.file_id || !!file;
                const current = node.active_version === id;
                const final = node.final_version === id;
                const parameters = file?.file.generation?.parameters;
                return (
                  <section
                    key={id}
                    aria-label={
                      leftVersion
                        ? t("canvas.comparisonWithValue", { 0: side })
                        : t("canvas.versionPreview")
                    }
                    className="flex min-w-0 flex-col gap-2 p-3"
                  >
                    {leftVersion && (
                      <span className="text-xs font-medium sm:hidden">
                        {side} · {options.find((option) => option.value === id)?.label}
                      </span>
                    )}
                    {!synchronized && (
                      <div className="flex min-h-20 flex-col overflow-hidden rounded-lg border border-border bg-muted/30 sm:grow">
                        <CanvasVersionPreview
                          sessionId={store.sessionId}
                          document={document}
                          version={version}
                          compact
                        />
                      </div>
                    )}
                    {version.prompt && (
                      <p className="max-h-20 overflow-auto whitespace-pre-wrap text-xs leading-5 [overflow-wrap:anywhere]">
                        <span className="mr-2 text-caption font-medium text-muted-foreground">
                          {t("common.prompt")}
                        </span>
                        {version.prompt}
                      </p>
                    )}
                    <details className="text-caption text-muted-foreground">
                      <CanvasSummary className="py-0 text-caption font-normal">
                        {new Date(version.created_at).toLocaleString(locale())}
                        <span className="ml-auto font-medium">{t("common.details")}</span>
                      </CanvasSummary>
                      <div className="mt-2 space-y-2 rounded-md bg-muted/50 p-2 [overflow-wrap:anywhere]">
                        <p className="select-text">
                          {version.turn_id ?? t("canvas.importedResult")}
                        </p>
                        {version.settings && (
                          <VersionData
                            label={t("canvas.generationSettings")}
                            data={version.settings}
                          />
                        )}
                        {parameters && (
                          <VersionData label={t("canvas.actualToolParameters")} data={parameters} />
                        )}
                      </div>
                    </details>
                    <div className="mt-auto flex flex-wrap items-center gap-1">
                      <Button
                        size="xs"
                        variant={current ? "secondary" : "outline"}
                        aria-pressed={current}
                        disabled={readonly || !available || current}
                        onClick={() => select(id)}
                      >
                        {current && <Check />}
                        {current ? t("common.current") : t("canvas.useThisVersion")}
                      </Button>
                      <Button
                        size="xs"
                        variant={final ? "secondary" : "ghost"}
                        aria-pressed={final}
                        disabled={readonly || !available || final}
                        onClick={() => select(id, true)}
                      >
                        <Flag className={final ? "fill-primary text-primary" : undefined} />
                        {final ? t("common.final") : t("common.markFinal")}
                      </Button>
                      {file && manager?.openCanvas && (
                        <Button
                          size="icon-xs"
                          variant="ghost"
                          className="ml-auto"
                          title={t("common.openInFiles")}
                          aria-label={t("common.openInFiles")}
                          onClick={() => {
                            setOpen(false);
                            manager.openCanvas?.({ itemId: file.id, file: file.file });
                          }}
                        >
                          <FolderOpen />
                        </Button>
                      )}
                    </div>
                  </section>
                );
              })}
            </div>
          </div>
          {error && (
            <p role="alert" className="px-4 py-2 text-xs text-destructive">
              {error}
            </p>
          )}
        </Dialog.Content>
      </Dialog.Portal>
    </Dialog.Root>
  );
}

function VersionData({ label, data }: { label: string; data: unknown }) {
  return (
    <div>
      <p className="mb-1 font-medium text-foreground">{label}</p>
      <pre className="max-h-32 select-text overflow-auto whitespace-pre-wrap">
        {JSON.stringify(data, null, 2)}
      </pre>
    </div>
  );
}
