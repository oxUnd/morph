import { CornerDownLeft, PanelsTopLeft } from "lucide-react";
import { useCanvas } from "@/lib/canvas-context";
import { useFileManager } from "@/lib/file-context";
import { fileKey, type ManagedFile } from "@/lib/files";
import { FileAction } from "./file-action";
import { GenerationPrompt } from "./generation-prompt";

export function FileActions({
  file,
  generated = false,
  viewer = false,
  menu = false,
  onAction,
}: {
  file: ManagedFile;
  generated?: boolean;
  viewer?: boolean;
  menu?: boolean;
  onAction?: () => void;
}) {
  const manager = useFileManager();
  const canvas = useCanvas();
  return (
    <span
      className={
        menu
          ? "flex min-w-0 flex-col items-stretch gap-1"
          : "flex min-w-0 max-w-full flex-wrap items-center gap-1"
      }
    >
      {canvas && (
        <FileAction
          icon={PanelsTopLeft}
          menu={menu}
          viewer={viewer}
          aria-label={`Add ${file.name} to canvas`}
          label="Add to canvas"
          onClick={() =>
            void canvas.addFile(file).then(() => {
              manager?.close();
              onAction?.();
            })
          }
        />
      )}
      {(file.generation || generated) && (
        <GenerationPrompt
          key={`${fileKey(file)}:${file.version ?? file.modified_at}`}
          file={file}
        />
      )}
      {manager?.attach && (
        <FileAction
          icon={CornerDownLeft}
          menu={menu}
          viewer={viewer}
          aria-label={`Use ${file.name} in next message`}
          label="Use in message"
          onClick={() => {
            manager.attach?.(file);
            onAction?.();
          }}
        />
      )}
    </span>
  );
}
