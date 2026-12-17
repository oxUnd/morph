import { FolderOpen } from "lucide-react";
import {
  type CSSProperties,
  type ReactNode,
  useCallback,
  useContext,
  useLayoutEffect,
  useMemo,
  useRef,
  useState,
} from "react";
import { PanelResizeHandle } from "@/components/ui/panel-resize-handle";
import { PanelToggle } from "@/components/ui/panel-toggle";
import { usePanelPreference } from "@/hooks/use-panel-preference";
import { usePanelWidth, WorkspacePanesContext } from "@/hooks/use-panel-width";
import { useSessionStreams } from "@/hooks/use-session-stream";
import { useMessages } from "@/i18n";
import { useCanvas } from "@/lib/canvas-context";
import { FileContext, useFileManager } from "@/lib/file-context";
import type { CanvasFileSource, FileReference, ManagedFile } from "@/lib/files";
import { cn } from "@/lib/utils";
import { FilePanel } from "./file-panel";
import { useUploadRecovery } from "./upload-center";

export function FileManagerProvider({
  sessionId,
  children,
  canvasFiles,
  shared = false,
  canvasOnly = false,
}: {
  sessionId: string;
  children: ReactNode;
  canvasFiles?: CanvasFileSource[];
  shared?: boolean;
  canvasOnly?: boolean;
}) {
  const t = useMessages();

  const streams = useSessionStreams();
  useUploadRecovery(sessionId, !shared && !canvasOnly);
  const container = useRef<HTMLDivElement>(null);
  const [visible, setVisible] = usePanelPreference(
    shared ? null : `morph.panel-open.files.${sessionId}`,
  );
  const canvas = !!useCanvas()?.visible;
  const setPanes = useContext(WorkspacePanesContext);
  const panel = usePanelWidth("files", container, { files: visible, canvas });
  useLayoutEffect(() => {
    setPanes?.({ files: visible, canvas });
    return () => setPanes?.(null);
  }, [setPanes, visible, canvas]);
  const [selected, setSelected] = useState<FileReference | null>(null);
  const [canvasItem, setCanvasItem] = useState<string | null>(null);
  const selectFile = useCallback(
    (file: FileReference | null) => {
      if (canvasOnly) {
        const source = file
          ? canvasFiles?.find(
              (source) =>
                (file.artifact && file.artifact === source.file.artifact) ||
                ((!file.root || file.root === source.file.root) && file.path === source.file.path),
            )
          : undefined;
        setCanvasItem(source?.itemId ?? null);
        setSelected(null);
      } else {
        setCanvasItem(null);
        setSelected(file);
      }
    },
    [canvasOnly, canvasFiles],
  );
  const context = useMemo(
    () => ({
      sessionId,
      visible,
      canvasOnly,
      open(file?: FileReference) {
        selectFile(file ?? null);
        setVisible(true);
      },
      openCanvas(source: CanvasFileSource) {
        if (canvasOnly) {
          setCanvasItem(source.itemId);
          setSelected(null);
        } else selectFile(source.file);
        setVisible(true);
      },
      close() {
        setVisible(false);
      },
      attach: canvasOnly
        ? undefined
        : (file: ManagedFile) => {
            streams.get(sessionId).attach(file);
            setVisible(false);
          },
      retryGeneration: canvasOnly
        ? undefined
        : async (file: ManagedFile) => {
            await streams.get(sessionId).retryGeneration(file);
            setVisible(false);
          },
    }),
    [sessionId, visible, streams, canvasOnly, selectFile, setVisible],
  );
  const source = canvasOnly
    ? canvasFiles?.find((source) => source.itemId === canvasItem)
    : undefined;
  const filePanel = visible && (
    <div
      key="files"
      className="relative h-full min-h-0 w-full min-w-0 shrink-0 lg:w-[var(--file-panel-width)]"
    >
      <PanelResizeHandle
        label={t("files.resizeFileManager")}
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
        key={sessionId}
        sessionId={sessionId}
        selected={canvasOnly ? (source?.file ?? null) : selected}
        onSelect={selectFile}
        onClose={context.close}
        canvasFiles={canvasOnly ? (canvasFiles ?? []) : undefined}
        canvasFile={source}
        onCanvasSelect={context.openCanvas}
      />
    </div>
  );
  return (
    <FileContext value={context}>
      <div
        ref={container}
        className="flex h-full min-h-0 min-w-0"
        style={{ "--file-panel-width": `${panel.width}px` } as CSSProperties}
      >
        <div className={cn("min-h-0 min-w-0 flex-1", visible && "hidden lg:block")}>{children}</div>
        {filePanel}
      </div>
    </FileContext>
  );
}

export function FilesButton() {
  const t = useMessages();

  const manager = useFileManager();
  if (!manager) return null;
  return (
    <PanelToggle
      icon={FolderOpen}
      label={t("common.files")}
      open={manager.visible}
      onClick={() => (manager.visible ? manager.close() : manager.open())}
    />
  );
}
