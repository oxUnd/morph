import { fileMentions } from "./file-mentions";
import { type FileReference, fileKey, fileReference, fileUri, type ManagedFile } from "./files";
import { resourceMessageDisplay } from "./input-resources";
import { quotedMessage } from "./quoted-reply";

export interface DraftFile {
  id: string;
  file: ManagedFile;
}

export class AttachmentUploadError extends Error {
  constructor(
    message: string,
    readonly remaining: File[],
  ) {
    super(message);
    this.name = "AttachmentUploadError";
  }
}

const separator = "\n\nAttached files:\n";
const modelContext = "\n\nAttached local files for file and media tools:\n";

export function fileMessageDisplay(text: string): string {
  text = resourceMessageDisplay(text);
  const offset = text.lastIndexOf(modelContext);
  if (offset < 0) return text;
  const display = text.slice(0, offset);
  try {
    const files: unknown = JSON.parse(text.slice(offset + modelContext.length));
    if (
      Array.isArray(files) &&
      files.length > 0 &&
      files.every(
        (file) => file && typeof file.path === "string" && typeof file.mime === "string",
      ) &&
      new Set([
        ...messageFiles(display).files.map(({ reference }) => fileKey(reference)),
        ...fileMentions(quotedMessage(messageFiles(display).text).text).map(({ reference }) =>
          fileKey(reference),
        ),
      ]).size === files.length
    )
      return display;
  } catch {
    /* Ordinary user text remains unchanged. */
  }
  return text;
}

export function messageWithFiles(text: string, files: DraftFile[]): string {
  const prompt = text.trim() || (files.length ? "Use the attached files." : "");
  if (!files.length) return prompt;
  return (
    prompt +
    separator +
    files
      .map(({ file }) => {
        const name = file.name.replace(/[\\[\]\r\n]/g, (value) =>
          value === "\n" || value === "\r" ? " " : `\\${value}`,
        );
        return `- [${name}](${fileUri(file)})`;
      })
      .join("\n")
  );
}

export function messageFiles(text: string): {
  text: string;
  files: { name: string; reference: FileReference }[];
} {
  const start = text.lastIndexOf(separator);
  const unchanged = { text, files: [] };
  if (start < 0) return unchanged;
  const files = [];
  for (const line of text.slice(start + separator.length).split("\n")) {
    const match = /^- \[((?:\\.|[^\]\\])*)\]\(((?:morph-file|files):\/\/[^\s]+)\)$/.exec(line);
    const reference = match?.[2] ? fileReference(match[2]) : null;
    if (!match || !reference) return unchanged;
    files.push({ name: (match[1] ?? "").replace(/\\([\\[\]])/g, "$1"), reference });
  }
  return { text: text.slice(0, start), files };
}
