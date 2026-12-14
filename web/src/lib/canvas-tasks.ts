import { type CanvasDocument, type CanvasItem, canvasOutputType, type Point } from "./canvas";
import { type CanvasGeneration, currentVersion, versionFile } from "./canvas-creative";
import { createLinked } from "./canvas-wiring";

export const tasks = {
  agent: {
    title: "Agent task",
    output: "text",
    hint: "Work with the selected inputs in Chat. Tool permissions and approvals apply.",
  },
  extract_audio: {
    title: "Extract audio",
    output: "audio",
    hint: "Save the first audio track as AAC in an M4A file.",
  },
  replace_audio: {
    title: "Replace audio",
    output: "video",
    hint: "Keep the picture. Replace the soundtrack, trimming or padding it to the video length.",
  },
  mix_audio: {
    title: "Mix audio",
    output: "video",
    hint: "Mix both soundtracks equally. Both inputs need audio.",
  },
  add_audio: {
    title: "Add audio track",
    output: "video",
    hint: "Keep the original soundtrack and add a second selectable track.",
  },
  merge_video: {
    title: "Merge videos",
    output: "video",
    hint: "Join two videos in order. Use matching dimensions and an audio track on each.",
  },
  trim_video: {
    title: "Trim video",
    output: "video",
    hint: "Save a section of this video as MP4.",
  },
  extract_frame: {
    title: "Extract frame",
    output: "image",
    hint: "Save one frame as a PNG at the selected time.",
  },
  convert_video: {
    title: "Convert to MP4",
    output: "video",
    hint: "Encode as H.264 with AAC audio when available.",
  },
} as const;
export type Task = keyof typeof tasks;
export function taskOf(item?: CanvasItem): Task | undefined {
  const op = item?.kind === "generation" ? item.settings?.operation : undefined;
  return op && Object.hasOwn(tasks, op) ? (op as Task) : undefined;
}

export function availableTasks(items: CanvasItem[]): Task[] {
  if (items.some((item) => item.kind === "frame")) return [];
  const types = items.map(canvasOutputType);
  const result: Task[] = ["agent"];
  if (types.length === 1 && types[0] === "video")
    result.push("extract_audio", "trim_video", "extract_frame", "convert_video");
  if (types.length === 1 && types[0] === "audio") result.push("extract_audio");
  if (
    types.length === 2 &&
    types.includes("video") &&
    types.every((type) => type === "audio" || type === "video")
  ) {
    result.push("replace_audio", "mix_audio", "add_audio");
    if (types.every((type) => type === "video")) result.push("merge_video");
  }
  return result;
}

export function taskInputs(doc: CanvasDocument, id: string) {
  const inputs = (doc.edges ?? [])
    .filter((edge) => edge.target === id)
    .sort((left, right) => Number(right.role === "subject") - Number(left.role === "subject"))
    .flatMap((edge) => doc.items.find((item) => item.id === edge.source) ?? []);
  if (
    inputs.length === 2 &&
    taskOf(doc.items.find((item) => item.id === id)) !== "agent" &&
    canvasOutputType(inputs[0]) === "audio" &&
    canvasOutputType(inputs[1]) === "video"
  )
    inputs.reverse();
  return inputs;
}

export function createTask(
  doc: CanvasDocument,
  ids: string[],
  task: Task,
  blocked: string[],
  point?: Point,
) {
  const items = ids.flatMap((id) => doc.items.find((item) => item.id === id) ?? []);
  if (items.length !== ids.length || !availableTasks(items).includes(task))
    throw new Error("Choose compatible inputs for this task.");
  const at = point ?? {
    x: Math.max(0, ...items.map((item) => item.x + item.width)) + 64,
    y: items[0]?.y ?? 0,
  };
  const spec = tasks[task];
  const next = createLinked(doc, ids, spec.output, at, blocked);
  const node = next.document.items.find((item) => item.id === next.id);
  if (node?.kind !== "generation") throw new Error("Could not create task.");
  node.title = spec.title;
  node.prompt = task === "agent" ? "" : spec.hint;
  node.height = task === "agent" ? 320 : 360;
  node.settings = {
    operation: task,
    ...(task === "trim_video"
      ? { start_time: 0, duration: 5 }
      : task === "extract_frame"
        ? { start_time: 0 }
        : {}),
  };
  if (task !== "agent" && items.length === 2) {
    const primary = items.find((item) => canvasOutputType(item) === "video");
    for (const edge of next.document.edges ?? [])
      if (edge.target === node.id)
        edge.role = edge.source === primary?.id ? "subject" : "reference";
  }
  return next;
}

export function editFiles(doc: CanvasDocument, node: CanvasGeneration, task: Task) {
  const inputs = taskInputs(doc, node.id);
  if (!availableTasks(inputs).includes(task))
    throw new Error("Connect the required video and audio inputs before running.");
  const files = inputs.map((item) => {
    const file =
      item.kind === "file"
        ? item.file
        : item.kind === "generation"
          ? versionFile(doc, currentVersion(doc, item))?.file
          : undefined;
    if (!file)
      throw new Error("Select a saved result on each input first. No upstream steps were run.");
    return file;
  });
  if (files.length === 2 && !files[0].mime.startsWith("video/"))
    throw new Error("Choose a video as the picture source.");
  return files;
}
