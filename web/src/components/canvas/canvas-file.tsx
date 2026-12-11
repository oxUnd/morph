import { useQuery } from "@tanstack/react-query";
import { File } from "lucide-react";
import { useEffect, useRef, useState } from "react";
import { FileThumbnail } from "@/components/files/file-thumbnail";
import { api } from "@/lib/api";
import type { CanvasItem } from "@/lib/canvas";
import { useCanvas } from "@/lib/canvas-context";
import { useFileManager } from "@/lib/file-context";

export function CanvasFile({
  sessionId,
  item,
}: {
  sessionId: string;
  item: Extract<CanvasItem, { kind: "file" }>;
}) {
  const shared = useCanvas()?.shared;
  const manager = useFileManager();
  const container = useRef<HTMLDivElement>(null);
  const [nearby, setNearby] = useState(typeof IntersectionObserver === "undefined");
  const [url, setUrl] = useState("");
  const file = item.file;
  const image = file.mime.startsWith("image/");
  const query = useQuery({
    queryKey: ["canvas-file", sessionId, item.id, file.version ?? file.modified_at],
    queryFn: ({ signal }) => api.canvasFile(sessionId, item.id, signal),
    enabled: !!shared && nearby && image,
    retry: false,
    gcTime: 0,
  });
  useEffect(() => {
    if (!container.current || typeof IntersectionObserver === "undefined") return;
    const observer = new IntersectionObserver((entries) =>
      setNearby(entries.some((entry) => entry.isIntersecting)),
    );
    observer.observe(container.current);
    return () => observer.disconnect();
  }, []);
  useEffect(() => {
    if (!query.data) {
      setUrl("");
      return;
    }
    const url = URL.createObjectURL(query.data);
    setUrl(url);
    return () => URL.revokeObjectURL(url);
  }, [query.data]);
  return (
    <div ref={container} className="relative min-h-0 flex-1 overflow-hidden rounded-b-lg">
      <button
        type="button"
        aria-label={`Preview ${file.name}`}
        className="flex size-full items-center justify-center bg-muted outline-none focus-visible:ring-2 focus-visible:ring-ring"
        onClick={() =>
          manager?.openCanvas ? manager.openCanvas({ itemId: item.id, file }) : manager?.open(file)
        }
      >
        {!shared ? (
          <FileThumbnail
            sessionId={sessionId}
            file={file}
            className="size-full rounded-none [&>svg]:size-10"
          />
        ) : image && url ? (
          <img src={url} alt={file.name} className="size-full object-contain" />
        ) : (
          <File className="size-10 text-muted-foreground" />
        )}
      </button>
      {!image && (
        <span className="pointer-events-none absolute bottom-2 right-2 rounded bg-card/90 px-1.5 py-0.5 text-[10px] uppercase text-muted-foreground">
          {file.mime.split("/")[0] || "file"}
        </span>
      )}
    </div>
  );
}
