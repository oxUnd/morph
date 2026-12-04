import { FolderOpen } from "lucide-react";
import { type ReactNode, useMemo, useState } from "react";
import { Button } from "@/components/ui/button";
import { useSessionStreams } from "@/hooks/use-session-stream";
import { FileContext, useFileManager } from "@/lib/file-context";
import type { FileReference, ManagedFile } from "@/lib/files";
import { cn } from "@/lib/utils";
import { FilePanel } from "./file-panel";

export function FileManagerProvider({
  sessionId,
  children,
}: {
  sessionId: string;
  children: ReactNode;
}) {
  const streams = useSessionStreams();
  const [visible, setVisible] = useState(false);
  const [selected, setSelected] = useState<FileReference | null>(null);
  const context = useMemo(
    () => ({
      sessionId,
      visible,
      open(file?: FileReference) {
        setSelected(file ?? null);
        setVisible(true);
      },
      close() {
        setVisible(false);
      },
      attach(file: ManagedFile) {
        streams.get(sessionId).attach(file);
        setVisible(false);
      },
    }),
    [sessionId, visible, streams],
  );
  return (
    <FileContext value={context}>
      <div className="flex h-full min-h-0 min-w-0">
        <div className={cn("min-h-0 min-w-0 flex-1", visible && "hidden lg:block")}>{children}</div>
        {visible && (
          <FilePanel
            sessionId={sessionId}
            selected={selected}
            onSelect={setSelected}
            onClose={context.close}
          />
        )}
      </div>
    </FileContext>
  );
}

export function FilesButton() {
  const manager = useFileManager();
  if (!manager) return null;
  return (
    <Button
      size="sm"
      variant={manager.visible ? "secondary" : "ghost"}
      aria-expanded={manager.visible}
      onClick={() => (manager.visible ? manager.close() : manager.open())}
    >
      <FolderOpen />
      Files
    </Button>
  );
}
