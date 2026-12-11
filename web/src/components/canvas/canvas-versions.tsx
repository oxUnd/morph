import * as Popover from "@radix-ui/react-popover";
import { Check, Columns2, Flag, X } from "lucide-react";
import { useState } from "react";
import { MediaPreview } from "@/components/files/media-preview";
import { Button } from "@/components/ui/button";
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

function VersionMedia({ sessionId, item }: { sessionId: string; item: CanvasFileItem }) {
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
  return (
    <MediaPreview
      name={file.name}
      mime={isHeif(file) && !manager?.canvasOnly ? "image/jpeg" : file.mime}
      url={url}
      onError={() => setFailed(url)}
    />
  );
}

export function CanvasVersionPreview({
  sessionId,
  document,
  version,
}: {
  sessionId: string;
  document: CanvasDocument;
  version?: CanvasVersion;
}) {
  const file = versionFile(document, version);
  return (
    <div className="relative min-h-40 min-w-0 flex-1 overflow-auto bg-muted/30">
      {file ? (
        <VersionMedia key={file.id} sessionId={sessionId} item={file} />
      ) : version?.text !== undefined ? (
        <p className="whitespace-pre-wrap break-words p-4 text-sm leading-6">{version.text}</p>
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
}: {
  store: CanvasStore;
  node: CanvasGeneration;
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
          size="sm"
          variant="ghost"
          disabled={!versions.length}
          aria-label={`Review ${node.modality} versions`}
        >
          <Columns2 />
          {versions.length} versions
        </Button>
      </Popover.Trigger>
      <Popover.Portal>
        <Popover.Content
          aria-label="Compare creation versions"
          sideOffset={8}
          collisionPadding={16}
          className="z-[80] flex max-h-[85dvh] w-[min(68rem,calc(100vw-2rem))] flex-col overflow-hidden rounded-xl border border-border bg-popover text-popover-foreground shadow-xl outline-none"
        >
          <header className="flex shrink-0 items-center gap-2 border-b border-border p-4">
            <h2 className="flex-1 text-sm font-medium">Compare versions</h2>
            <Popover.Close asChild>
              <Button size="icon-sm" variant="ghost" aria-label="Close version review">
                <X />
              </Button>
            </Popover.Close>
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
                  className="flex min-h-80 min-w-0 flex-col bg-popover"
                >
                  <select
                    aria-label={`${side} version`}
                    value={id}
                    onChange={(event) => change(event.target.value)}
                    className="m-3 h-9 rounded-md border border-input bg-background px-2 text-sm"
                  >
                    {versions.map((version, index) => (
                      <option key={version.id} value={version.id}>
                        Version {index + 1}
                        {version.id === node.final_version ? " · Final" : ""}
                        {version.id === node.active_version ? " · Current" : ""}
                      </option>
                    ))}
                  </select>
                  <div className="flex h-64 shrink-0 flex-col">
                    <CanvasVersionPreview
                      sessionId={store.sessionId}
                      document={document}
                      version={version}
                    />
                  </div>
                  <p className="max-h-28 overflow-auto whitespace-pre-wrap break-words p-4 text-xs text-muted-foreground">
                    {version?.prompt}
                  </p>
                  <div className="mt-auto flex flex-wrap gap-1 border-t border-border p-3">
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
