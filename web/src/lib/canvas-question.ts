import { msg } from "@/i18n";
import type { ManagedFile } from "./files";

export interface CanvasQuestion {
  node_id: string;
  modality?: "image" | "video" | "audio" | "text";
  target: boolean;
  again: boolean;
  prompt: string;
  references: ManagedFile[];
  settings: {
    ratio?: string;
    ratio_source?: string;
    size?: string;
    duration?: number;
    duration_source?: string;
    count?: number;
    operation?: string;
    edits?: { id: string; label: string }[];
  };
}

export function questionText(questions: CanvasQuestion[] | undefined, fallback: string) {
  if (!questions?.length)
    return fallback === "Canvas request:" ||
      /^Generate the selected Canvas workflow \(\d+ steps\)\.$/.test(fallback)
      ? msg("chat.canvasOrigin")
      : fallback;
  return (
    questions
      .map((q) =>
        [q.prompt, ...(q.settings.edits ?? []).map((edit) => edit.label)]
          .filter(Boolean)
          .join("\n"),
      )
      .filter(Boolean)
      .join("\n\n") || msg("chat.canvasOrigin")
  );
}
