import { msg } from "@/i18n";
import { externalToolPresentation } from "./external-tool-presentation";

const labels: Record<string, Parameters<typeof msg>[0]> = {
  exec: "common.runCommand",
  background: "tools.manageBackgroundProcess",
  monitor: "tools.monitorProgress",
  spawn_agent: "common.startAgent",
  send_message: "common.messageAgent",
  followup_task: "tools.continueAgentTask",
  interrupt_agent: "common.stopAgent",
  list_agents: "common.listAgents",
  read_agent: "tools.readAgentActivity",
  wait_agent: "tools.waitForAgentUpdates",
  ask_user: "tools.askAQuestion",
  request_permissions: "tools.requestPermission",
  file_read: "common.readFile",
  file_list: "common.listFiles",
  file_info: "common.inspectFile",
  apply_patch: "common.editFiles",
  checkpoint: "tools.restoreCheckpoint",
  file_tags: "tools.fileTags",
  canvas_inspect: "tools.inspectCanvas",
  canvas_apply: "tools.applyCanvasOperations",
  config_validate: "tools.checkConfiguration",
  tasks: "tools.manageScheduledTasks",
  credits: "common.checkUsage",
  memory: "common.readMemory",
  memory_preference: "tools.savePreference",
  memory_update: "common.updateMemory",
  activate_skill: "common.loadSkill",
  img_info: "common.inspectImage",
  img_gen: "tools.generateImage",
  img_qa: "common.analyzeImage",
  img_inpaint: "tools.editImageRegion",
  img_compose: "tools.composeImages",
  img_annotate: "tools.annotateImage",
  img_resize: "common.resizeImage",
  img_convert: "common.convertImage",
  vid_depth: "canvas.extractVideoDepth",
  vid_gen: "tools.generateVideo",
  audio_gen: "tools.generateAudio",
  tool_create: "common.createTool",
  tool_promote: "common.saveTool",
  tool_delete: "common.deleteTool",
  tool_history: "tools.readToolHistory",
  tool_diff: "tools.compareToolVersions",
  tool_rollback: "tools.restoreToolVersion",
};

export function toolDisplayName(name: string, args?: unknown): string {
  const external = externalToolPresentation(name, args);
  if (external) return external.label;
  return Object.hasOwn(labels, name) ? msg(labels[name]) : name;
}
