import { CircleHelp, CornerDownLeft } from "lucide-react";
import { useId } from "react";
import { Button } from "@/components/ui/button";
import { useFileManager } from "@/lib/file-context";
import type { ManagedFile } from "@/lib/files";

export function FileActions({
  file,
  generated = false,
}: {
  file: ManagedFile;
  generated?: boolean;
}) {
  const manager = useFileManager();
  const id = useId();
  return (
    <span className="flex shrink-0 items-center gap-1">
      {(file.generation || generated) && (
        <span className="group/prompt relative">
          <Button
            variant="ghost"
            size="icon-sm"
            aria-label="View generation prompt"
            aria-describedby={id}
          >
            <CircleHelp className="size-4" />
          </Button>
          <span
            id={id}
            role="tooltip"
            className="absolute right-0 top-full z-50 hidden max-h-72 w-[min(360px,75vw)] overflow-auto rounded-md border border-border bg-background p-3 text-left text-xs leading-6 text-foreground group-hover/prompt:block group-focus-within/prompt:block"
          >
            <span className="mb-1 block font-medium">Generation prompt</span>
            <span className="block whitespace-pre-wrap break-words [overflow-wrap:anywhere]">
              {file.generation?.prompt || "The generation prompt is unavailable for this file."}
            </span>
          </span>
        </span>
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
