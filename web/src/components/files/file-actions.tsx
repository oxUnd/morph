import { CornerDownLeft, PanelsTopLeft } from "lucide-react";
import { Button } from "@/components/ui/button";
import { useCanvas } from "@/lib/canvas-context";
import { useFileManager } from "@/lib/file-context";
import { fileKey, type ManagedFile } from "@/lib/files";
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
        <Button
          variant="ghost"
          size="sm"
          className={
            menu
              ? "h-8 w-full justify-start px-2 text-xs"
              : viewer
                ? "size-8 p-0 @min-[720px]/file:w-auto @min-[720px]/file:px-2"
                : "h-8 text-xs"
          }
          aria-label={`Add ${file.name} to canvas`}
          title="Add to canvas"
          onClick={() =>
            void canvas.addFile(file).then(() => {
              manager?.close();
              onAction?.();
            })
          }
        >
          <PanelsTopLeft className="size-3.5" />
          <span
            className={
              menu
                ? "inline"
                : viewer
                  ? "hidden @min-[720px]/file:inline"
                  : "hidden @min-[440px]/file:inline"
            }
          >
            Add to canvas
          </span>
        </Button>
      )}
      {(file.generation || generated) && (
        <GenerationPrompt
          key={`${fileKey(file)}:${file.version ?? file.modified_at}`}
          file={file}
        />
      )}
      {manager?.attach && (
        <Button
          variant="ghost"
          size="sm"
          className={
            menu
              ? "h-8 w-full justify-start px-2 text-xs"
              : viewer
                ? "size-8 p-0 @min-[720px]/file:w-auto @min-[720px]/file:px-2"
                : "h-8 text-xs"
          }
          aria-label={`Use ${file.name} in next message`}
          title="Use in message"
          onClick={() => {
            manager.attach?.(file);
            onAction?.();
          }}
        >
          <CornerDownLeft className="size-3.5" />
          <span
            className={
              menu
                ? "inline"
                : viewer
                  ? "hidden @min-[720px]/file:inline"
                  : "hidden @min-[440px]/file:inline"
            }
          >
            Use in message
          </span>
        </Button>
      )}
    </span>
  );
}
