import { ChevronRight, FileText } from "lucide-react";
import { createContext, type ReactNode, useContext, useState } from "react";
import { useManagedFile } from "@/hooks/use-managed-file";
import { useFileManager } from "@/lib/file-context";
import type { FileReference } from "@/lib/files";
import { cn } from "@/lib/utils";
import { FileActions } from "./file-actions";

const FileLinkScope = createContext(false);

export function FileLink({
  reference,
  children,
}: {
  reference: FileReference;
  children: ReactNode;
}) {
  const manager = useFileManager();
  const nested = useContext(FileLinkScope);
  if (nested) return <>{children}</>;
  return (
    <button
      type="button"
      className="inline break-all text-left text-primary underline underline-offset-4 hover:text-foreground focus-visible:outline-2 focus-visible:outline-ring"
      onClick={() => manager?.open(reference)}
    >
      <FileLinkScope value={true}>{children}</FileLinkScope>
    </button>
  );
}

export function FileMedia({
  sessionId,
  reference,
  alt,
  generated = false,
}: {
  sessionId: string;
  reference: FileReference;
  alt: string;
  generated?: boolean;
}) {
  const [expanded, setExpanded] = useState(false);
  const nested = useContext(FileLinkScope);
  const { metadata, content, objectUrl } = useManagedFile(sessionId, reference, {
    preview: !generated || expanded,
    collapseGenerated: !expanded,
  });
  const file = metadata.data;
  const collapsible = generated || !!file?.generation;
  const unavailable = metadata.isError || content.isError;
  const media =
    file?.mime.startsWith("image/") && objectUrl ? (
      <FileLink reference={file}>
        <img alt={alt} src={objectUrl} className="my-3 max-h-[460px] max-w-full object-contain" />
      </FileLink>
    ) : file?.mime.startsWith("video/") && objectUrl ? (
      // biome-ignore lint/a11y/useMediaCaption: generated media does not ship captions
      <video
        src={objectUrl}
        controls
        preload="metadata"
        className="my-3 max-h-[460px] max-w-full"
      />
    ) : (
      <span className="my-2 inline-flex items-center gap-2 text-sm">
        <FileText className="size-4 shrink-0 text-muted-foreground" />
        <FileLink reference={reference}>
          {alt || file?.name || reference.path || "Open file"}
        </FileLink>
        <span className="text-xs text-muted-foreground">
          {unavailable
            ? "File unavailable"
            : metadata.isPending || content.isFetching
              ? "Loading…"
              : "Preview file"}
        </span>
      </span>
    );
  if (collapsible) {
    if (nested) return <span>{file?.name || alt || "Generated file"}</span>;
    return (
      <span className="my-2 block min-w-0 rounded-md border border-border bg-background">
        <span className="flex items-center gap-2 px-3 py-2">
          <button
            type="button"
            aria-expanded={expanded}
            className="flex min-w-0 flex-1 items-center gap-2 rounded text-left text-xs focus-visible:outline-2 focus-visible:outline-ring"
            onClick={() => setExpanded(!expanded)}
          >
            <ChevronRight
              className={cn("size-3.5 shrink-0 text-muted-foreground", expanded && "rotate-90")}
            />
            <span className="truncate">{file?.name || alt || "Generated file"}</span>
            <span className="ml-auto text-[11px] text-muted-foreground">
              {expanded ? "Hide" : "Preview"}
            </span>
          </button>
          {file && <FileActions file={file} generated />}
        </span>
        {expanded && <span className="block min-w-0 border-t border-border px-3">{media}</span>}
      </span>
    );
  }
  return (
    <span className="relative inline-block max-w-full">
      {file && !nested && (
        <span className="absolute right-1 top-1 z-10 rounded bg-background/95">
          <FileActions file={file} />
        </span>
      )}
      {media}
    </span>
  );
}
