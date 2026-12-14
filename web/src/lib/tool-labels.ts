import { externalToolPresentation } from "./external-tool-presentation";

const labels: Record<string, string> = {
  exec: "Run command",
  background: "Manage background process",
  monitor: "Monitor progress",
  spawn_agent: "Start agent",
  send_message: "Message agent",
  followup_task: "Continue agent task",
  interrupt_agent: "Stop agent",
  list_agents: "List agents",
  read_agent: "Read agent activity",
  wait_agent: "Wait for agent updates",
  ask_user: "Ask a question",
  request_permissions: "Request permission",
  file_read: "Read file",
  file_list: "List files",
  file_info: "Inspect file",
  apply_patch: "Edit files",
  checkpoint: "Restore checkpoint",
  canvas_inspect: "Inspect canvas",
  canvas_apply: "Apply canvas operations",
  config_validate: "Check configuration",
  tasks: "Manage scheduled tasks",
  credits: "Check usage",
  memory: "Read memory",
  memory_preference: "Save preference",
  memory_update: "Update memory",
  activate_skill: "Load skill",
  img_info: "Inspect image",
  img_gen: "Generate image",
  img_qa: "Analyze image",
  img_inpaint: "Edit image region",
  img_compose: "Compose images",
  img_annotate: "Annotate image",
  img_resize: "Resize image",
  img_convert: "Convert image",
  vid_depth: "Extract video depth",
  vid_gen: "Generate video",
  audio_gen: "Generate audio",
  tool_create: "Create tool",
  tool_promote: "Save tool",
  tool_delete: "Delete tool",
  tool_history: "Read tool history",
  tool_diff: "Compare tool versions",
  tool_rollback: "Restore tool version",
};

export function toolDisplayName(name: string, args?: unknown): string {
  const external = externalToolPresentation(name, args);
  if (external) return external.label;
  return Object.hasOwn(labels, name) ? (labels[name] as string) : name;
}
