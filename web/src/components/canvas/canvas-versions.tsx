import * as Popover from "@radix-ui/react-popover";
import { Check, Columns2, Flag, X } from "lucide-react";
import { useState } from "react";
import { MediaPreview } from "@/components/files/media-preview";
import { useManagedFile } from "@/hooks/use-managed-file";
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
import { CanvasButton as Button } from "./canvas-button";

function VersionMedia({
  sessionId,
  item,
  compact = false,
}: {
  sessionId: string;
  item: CanvasFileItem;
  compact?: boolean;
}) {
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
          : "This browser could not preview this result. Open it in Files to download."}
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
        This result exceeds the preview limit. Open it in Files to download.
      </p>
    );
  if (!file || !url)
    return (
      <p role="status" className="p-4 text-sm text-muted-foreground">
        Loading result…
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
  const file = versionFile(document, version);
  return (
    <div
      className={`relative min-w-0 overflow-auto bg-muted/30 ${compact ? (file && !file.file.mime.startsWith("image/") ? "h-44 shrink-0" : "min-h-20 shrink-0") : "min-h-40 flex-1"}`}
    >
      {file ? (
        <VersionMedia key={file.id} sessionId={sessionId} item={file} compact={compact} />
      ) : version?.text !== undefined ? (
        <p className="max-h-48 overflow-auto whitespace-pre-wrap break-words p-2 text-[11px] leading-4">
          {version.text}
        </p>
      ) : (
        <p className="p-4 text-sm text-muted-foreground">
          This result is unavailable. Restore the referenced output or choose another version.
        </p>
      )}
    </div>
  );
}

export function CanvasVersionReview({
  store,
  node,
  compact = false,
}: {
  store: CanvasStore;
  node: CanvasGeneration;
  compact?: boolean;
}) {
  const [open, setOpen] = useState(false);
  const document = store.getSnapshot().document;
  const versions = generationVersions(document, node);
  const [left, setLeft] = useState("");
  const [right, setRight] = useState("");
  const [error, setError] = useState("");
  const manager = useFileManager();
  const readonly =
    store.getSnapshot().role === "viewer" || node.locked || node.status === "running";
  function select(id: string, final = false) {
    try {
      store.change(chooseVersion(document, node.id, id, final));
      setError("");
    } catch (failure) {
      setError(errorMessage(failure));
    }
  }
  return (
    <Popover.Root
      modal
      open={open}
      onOpenChange={(value) => {
        if (value) {
          setLeft(versions.at(-2)?.id ?? versions[0]?.id ?? "");
          setRight(node.active_version ?? versions.at(-1)?.id ?? "");
        }
        setOpen(value);
      }}
    >
      <Popover.Trigger asChild>
        <Button
          size={compact ? "icon-sm" : "sm"}
          variant="ghost"
          disabled={!versions.length}
          aria-label={`Review ${node.modality} versions`}
          title={`Review ${versions.length} versions`}
        >
          <Columns2 />
          {!compact && `${versions.length} versions`}
        </Button>
      </Popover.Trigger>
      <Popover.Portal>
        <Popover.Content
          data-canvas-control
          aria-label="Compare creation versions"
          sideOffset={8}
          collisionPadding={12}
          className="z-[80] flex max-h-[min(36rem,calc(100dvh-1.5rem))] w-[min(46rem,calc(100vw-1.5rem))] flex-col overflow-hidden rounded border border-border bg-popover text-popover-foreground shadow-md outline-none"
        >
          <header className="flex h-8 shrink-0 items-center gap-2 border-b border-border px-2">
            <h2 className="flex-1 text-[11px] font-medium">Compare versions</h2>
            <Button
              size="icon-sm"
              variant="ghost"
              aria-label="Close version review"
              onClick={() => setOpen(false)}
            >
              <X />
            </Button>
          </header>
          <div className="grid min-h-0 gap-px overflow-auto bg-border sm:grid-cols-2">
            {[
              { side: "Left", id: left, change: setLeft },
              { side: "Right", id: right, change: setRight },
            ].map(({ side, id, change }) => {
              const version = versions.find((version) => version.id === id);
              const available = !!version && (!version.file_id || !!versionFile(document, version));
              const file = versionFile(document, version);
              return (
                <section
                  key={side}
                  aria-label={`${side} comparison`}
                  className="flex min-w-0 flex-col bg-popover"
                >
                  <select
                    aria-label={`${side} version`}
                    value={id}
                    onChange={(event) => change(event.target.value)}
                    className="m-1.5 h-6 rounded-sm border border-input bg-background px-1.5 text-[11px]"
                  >
                    {versions.map((version, index) => (
                      <option key={version.id} value={version.id}>
                        Version {index + 1}
                        {version.id === node.final_version ? " · Final" : ""}
                        {version.id === node.active_version ? " · Current" : ""}
                      </option>
                    ))}
                  </select>
                  <div className="flex min-h-20 shrink-0 flex-col">
                    <CanvasVersionPreview
                      sessionId={store.sessionId}
                      document={document}
                      version={version}
                      compact
                    />
                  </div>
                  <p className="max-h-12 overflow-auto whitespace-pre-wrap break-words px-2 py-1.5 text-[11px] leading-4 text-muted-foreground">
                    {version?.prompt}
                  </p>
                  <div className="mt-auto flex flex-wrap gap-0.5 border-t border-border p-1">
                    <Button
                      size="sm"
                      variant={node.active_version === id ? "secondary" : "ghost"}
                      disabled={readonly || !available}
                      onClick={() => select(id)}
                    >
                      <Check />
                      {node.active_version === id ? "Current" : "Use this version"}
                    </Button>
                    <Button
                      size="sm"
                      variant={node.final_version === id ? "secondary" : "ghost"}
                      disabled={readonly || !available}
                      onClick={() => select(id, true)}
                    >
                      <Flag />
                      {node.final_version === id ? "Final" : "Mark final"}
                    </Button>
                    {file && (
                      <Button
                        size="sm"
                        variant="ghost"
                        onClick={() => manager?.openCanvas?.({ itemId: file.id, file: file.file })}
                      >
                        Open in Files
                      </Button>
                    )}
                  </div>
                </section>
              );
            })}
          </div>
          {error && (
            <p role="alert" className="px-4 py-2 text-xs text-destructive">
              {error}
            </p>
          )}
        </Popover.Content>
      </Popover.Portal>
    </Popover.Root>
  );
}
