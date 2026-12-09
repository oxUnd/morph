// Runtime results may contain JSON strings inside the public tool envelope.
export function parseJson(value: unknown): unknown {
  if (typeof value !== "string") return value;
  try {
    return JSON.parse(value);
  } catch {
    return value;
  }
}

export function asRecord(value: unknown): Record<string, unknown> {
  const parsed = parseJson(value);
  return parsed && typeof parsed === "object" && !Array.isArray(parsed)
    ? (parsed as Record<string, unknown>)
    : {};
}

export function toolFailed(value: unknown): boolean {
  const result = asRecord(value);
  return (
    result.ok === false ||
    result.success === false ||
    !!result.error ||
    (typeof result.exit_code === "number" && result.exit_code !== 0) ||
    (typeof asRecord(result.data).exit_code === "number" && asRecord(result.data).exit_code !== 0)
  );
}

export function toolOutput(value: unknown): string {
  const parsed = parseJson(value);
  if (typeof parsed === "string") return parsed;
  const record = asRecord(parsed);
  const data = asRecord(record.data);
  for (const source of [data, record]) {
    const output = [source.stdout, source.stderr]
      .filter((part) => typeof part === "string")
      .join("\n");
    if (output) return output;
    for (const key of ["output", "text", "content", "message", "error"]) {
      if (typeof source[key] === "string") return source[key];
    }
  }
  return "";
}

export function toolSummary(value: unknown): string {
  const args = asRecord(value);
  for (const key of [
    "query",
    "task_name",
    "command",
    "cmd",
    "path",
    "file_path",
    "url",
    "action",
  ]) {
    if (typeof args[key] === "string") return args[key];
  }
  return typeof value === "string" ? value : "";
}

export function spawnedAgentId(value: unknown): string {
  const result = asRecord(value);
  const data = asRecord(result.data);
  const text = asRecord(toolOutput(value));
  for (const source of [data, result, text, asRecord(text.data)]) {
    if (typeof source.agent_id === "string" && source.agent_id.trim()) return source.agent_id;
  }
  return "";
}
