import { CornerDownLeft } from "lucide-react";
import { Button } from "@/components/ui/button";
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
  return (
    <span className="flex shrink-0 items-center gap-1">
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
          onClick={() => manager.attach?.(file)}
        >
          <CornerDownLeft className="size-3.5" />
          <span className="hidden sm:inline">Use in message</span>
        </Button>
      )}
    </span>
  );
}
