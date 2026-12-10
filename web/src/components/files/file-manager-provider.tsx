import { FolderOpen } from "lucide-react";
import { type CSSProperties, type ReactNode, useMemo, useRef, useState } from "react";
import { Button } from "@/components/ui/button";
import { PanelResizeHandle } from "@/components/ui/panel-resize-handle";
import { usePanelWidth } from "@/hooks/use-panel-width";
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
  const container = useRef<HTMLDivElement>(null);
  const panel = usePanelWidth("files", container);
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
      async retryGeneration(file: ManagedFile) {
        await streams.get(sessionId).retryGeneration(file);
        setVisible(false);
      },
    }),
    [sessionId, visible, streams],
  );
  return (
    <FileContext value={context}>
      <div
        ref={container}
        className="flex h-full min-h-0 min-w-0"
        style={{ "--file-panel-width": `${panel.width}px` } as CSSProperties}
      >
        <div className={cn("min-h-0 min-w-0 flex-1", visible && "hidden lg:block")}>{children}</div>
        {visible && (
          <div className="relative h-full min-h-0 w-full min-w-0 shrink-0 lg:w-[var(--file-panel-width)]">
            <PanelResizeHandle
              label="Resize file manager"
              controls="file-manager-panel"
              edge="left"
              width={panel.width}
              min={panel.min}
              max={panel.max}
              onChange={panel.change}
              onCommit={panel.commit}
              onCancel={panel.cancel}
              onReset={panel.reset}
              className="hidden lg:flex"
            />
            <FilePanel
              sessionId={sessionId}
              selected={selected}
              onSelect={setSelected}
              onClose={context.close}
            />
          </div>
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
