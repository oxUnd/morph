import { FileText } from "lucide-react";
import { createContext, type ReactNode, useContext } from "react";
import { useManagedFile } from "@/hooks/use-managed-file";
import { useFileManager } from "@/lib/file-context";
import type { FileReference } from "@/lib/files";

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
}: {
  sessionId: string;
  reference: FileReference;
  alt: string;
}) {
  const { metadata, content, objectUrl } = useManagedFile(sessionId, reference);
  const file = metadata.data;
  if (file?.mime.startsWith("image/") && objectUrl) {
    return (
      <FileLink reference={file}>
        <img alt={alt} src={objectUrl} className="my-3 max-h-[460px] max-w-full object-contain" />
      </FileLink>
    );
  }
  if (file?.mime.startsWith("video/") && objectUrl) {
    return (
      // biome-ignore lint/a11y/useMediaCaption: generated media does not ship captions
      <video
        src={objectUrl}
        controls
        preload="metadata"
        className="my-3 max-h-[460px] max-w-full"
      />
    );
  }
  return (
    <span className="my-2 inline-flex items-center gap-2 text-sm">
      <FileText className="size-4 shrink-0 text-muted-foreground" />
      <FileLink reference={reference}>
        {alt || file?.name || reference.path || "Open file"}
      </FileLink>
      <span className="text-xs text-muted-foreground">
        {metadata.isError || content.isError
          ? "File unavailable"
          : metadata.isPending || content.isFetching
            ? "Loading…"
            : "Preview file"}
      </span>
    </span>
  );
}
