import {
  AudioLines,
  Bot,
  Camera,
  Clapperboard,
  Combine,
  FileAudio,
  ListMusic,
  Scissors,
  Volume2,
} from "lucide-react";
import { msg } from "@/i18n";
import type { CanvasItem, Point } from "@/lib/canvas";
import type { CanvasStore } from "@/lib/canvas-store";
import { availableTasks, createTask, type Task, tasks } from "@/lib/canvas-tasks";
import type { CanvasContextCommand } from "./canvas-context-menu";

export const taskIcons = {
  agent: Bot,
  extract_audio: FileAudio,
  replace_audio: Volume2,
  mix_audio: AudioLines,
  add_audio: ListMusic,
  merge_video: Combine,
  trim_video: Scissors,
  extract_frame: Camera,
  convert_video: Clapperboard,
};
export function taskActions(
  store: CanvasStore,
  items: CanvasItem[],
  blocked: string[],
  select: (id: string) => void,
  point?: Point,
): CanvasContextCommand[] {
  if ((!items.length && !point) || items.some((item) => item.locked || blocked.includes(item.id)))
    return [];
  return availableTasks(items).map((task: Task) => ({
    icon: taskIcons[task],
    label: task === "agent" ? msg("common.askAgent") : tasks[task].title,
    preserveFocus: true,
    action: () => {
      const next = createTask(
        store.getSnapshot().document,
        items.map((item) => item.id),
        task,
        blocked,
        point,
      );
      store.change(next.document);
      select(next.id);
    },
  }));
}
