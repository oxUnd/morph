import { msg } from "@/i18n";
import { type CanvasDocument, type CanvasItem, canvasOutputType, type Point } from "./canvas";
import { type CanvasGeneration, currentVersion, versionFile } from "./canvas-creative";
import { createLinked } from "./canvas-wiring";

export const tasks = {
  agent: {
    get title() {
      return msg("common.agentTask");
    },
    output: "text",
    get hint() {
      return msg("canvas.workWithTheSelectedInputsInChatTool");
    },
  },
  extract_audio: {
    get title() {
      return msg("common.extractAudio");
    },
    output: "audio",
    get hint() {
      return msg("canvas.saveTheFirstAudioTrackAsAACIn");
    },
  },
  replace_audio: {
    get title() {
      return msg("common.replaceAudio");
    },
    output: "video",
    get hint() {
      return msg("canvas.keepThePictureReplaceTheSoundtrackTrimmingOr");
    },
  },
  mix_audio: {
    get title() {
      return msg("common.mixAudio");
    },
    output: "video",
    get hint() {
      return msg("canvas.mixBothSoundtracksEquallyBothInputsNeedAudio");
    },
  },
  add_audio: {
    get title() {
      return msg("canvas.addAudioTrack");
    },
    output: "video",
    get hint() {
      return msg("canvas.keepTheOriginalSoundtrackAndAddASecond");
    },
  },
  merge_video: {
    get title() {
      return msg("common.mergeVideos");
    },
    output: "video",
    get hint() {
      return msg("canvas.joinTwoVideosInOrderUseMatchingDimensions");
    },
  },
  trim_video: {
    get title() {
      return msg("common.trimVideo");
    },
    output: "video",
    get hint() {
      return msg("canvas.saveASectionOfThisVideoAsMP4");
    },
  },
  extract_frame: {
    get title() {
      return msg("common.extractFrame");
    },
    output: "image",
    get hint() {
      return msg("canvas.saveOneFrameAsAPNGAtThe");
    },
  },
  convert_video: {
    get title() {
      return msg("canvas.convertToMP4");
    },
    output: "video",
    get hint() {
      return msg("canvas.encodeAsH264WithAACAudioWhen");
    },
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
    throw new Error(msg("canvas.chooseCompatibleInputsForThisTask"));
  const at = point ?? {
    x: Math.max(0, ...items.map((item) => item.x + item.width)) + 64,
    y: items[0]?.y ?? 0,
  };
  const spec = tasks[task];
  const next = createLinked(doc, ids, spec.output, at, blocked);
  const node = next.document.items.find((item) => item.id === next.id);
  if (node?.kind !== "generation") throw new Error(msg("canvas.couldNotCreateTask"));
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

export function taskInputFile(doc: CanvasDocument, item: CanvasItem) {
  if (item.kind === "file") return item.file;
  if (item.kind === "generation") return versionFile(doc, currentVersion(doc, item))?.file;
}

export function videoTaskSource(doc: CanvasDocument, task: Task | undefined, inputs: CanvasItem[]) {
  if ((task !== "trim_video" && task !== "extract_frame") || inputs.length !== 1) return;
  const file = taskInputFile(doc, inputs[0]);
  return file?.mime.startsWith("video/") ? file : undefined;
}

export function taskAction(task: Task, current: boolean, preview: boolean) {
  if (preview && task === "trim_video") return msg("canvas.saveClip");
  if (preview && task === "extract_frame") return msg("canvas.extractCurrentFrame");
  if (current) return msg("common.runAgain");
  return task === "agent" ? msg("common.runTask") : msg("common.process");
}

export function editFiles(doc: CanvasDocument, node: CanvasGeneration, task: Task) {
  const inputs = taskInputs(doc, node.id);
  if (!availableTasks(inputs).includes(task))
    throw new Error(msg("canvas.connectTheRequiredVideoAndAudioInputsBefore"));
  const files = inputs.map((item) => {
    const file = taskInputFile(doc, item);
    if (!file) throw new Error(msg("canvas.selectASavedResultOnEachInputFirst"));
    return file;
  });
  if (files.length === 2 && !files[0].mime.startsWith("video/"))
    throw new Error(msg("canvas.chooseAVideoAsThePictureSource"));
  return files;
}

export function workflowOrder(document: CanvasDocument, targets: string[]): string[] {
  const items = new Map(document.items.map((item) => [item.id, item]));
  const order: string[] = [];
  const visited = new Set<string>();
  function visit(id: string) {
    if (visited.has(id)) return;
    visited.add(id);
    if (taskOf(items.get(id))) {
      if (targets.includes(id)) order.push(id);
      return;
    }
    for (const edge of document.edges ?? []) if (edge.target === id) visit(edge.source);
    if (items.get(id)?.kind === "generation") order.push(id);
  }
  for (const id of targets) visit(id);
  return order;
}
