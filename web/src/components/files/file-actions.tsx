import { CornerDownLeft, PanelsTopLeft } from "lucide-react";
import { useMessages } from "@/i18n";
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
  const t = useMessages();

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
          aria-label={t("canvas.addToCanvas", { 0: file.name })}
          label={t("common.addToCanvas")}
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
          aria-label={t("files.useInNextMessage", { 0: file.name })}
          label={t("canvas.useInMessage")}
          onClick={() => {
            manager.attach?.(file);
            onAction?.();
          }}
        />
      )}
    </span>
  );
}
