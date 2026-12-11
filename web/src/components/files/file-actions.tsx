import { CornerDownLeft, PanelsTopLeft } from "lucide-react";
import { Button } from "@/components/ui/button";
import { useCanvas } from "@/lib/canvas-context";
import { useFileManager } from "@/lib/file-context";
import { fileKey, type ManagedFile } from "@/lib/files";
import { GenerationPrompt } from "./generation-prompt";

export function FileActions({
  file,
  generated = false,
}: {
  file: ManagedFile;
  generated?: boolean;
}) {
  const manager = useFileManager();
  const canvas = useCanvas();
  return (
    <span className="flex min-w-0 max-w-full flex-wrap items-center gap-1">
      {canvas && (
        <Button
          variant="ghost"
          size="sm"
          className="h-8 text-xs"
          aria-label={`Add ${file.name} to canvas`}
          title="Add to canvas"
          onClick={() => void canvas.addFile(file).then(() => manager?.close())}
        >
          <PanelsTopLeft className="size-3.5" />
          <span className="hidden @min-[440px]/file:inline">Add to canvas</span>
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
          className="h-8 text-xs"
          aria-label={`Use ${file.name} in next message`}
          title="Use in message"
          onClick={() => manager.attach?.(file)}
        >
          <CornerDownLeft className="size-3.5" />
          <span className="hidden @min-[440px]/file:inline">Use in message</span>
        </Button>
      )}
    </span>
  );
}
