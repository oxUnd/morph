import { fileMentions } from "./file-mentions";
import { type FileReference, fileKey, fileReference, fileUri, type ManagedFile } from "./files";
import { FILE_MODEL_CONTEXT, modelFileCount, resourceMessageDisplay } from "./input-resources";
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

export function fileMessageDisplay(text: string): string {
  text = resourceMessageDisplay(text);
  const offset = text.lastIndexOf(FILE_MODEL_CONTEXT);
  if (offset < 0) return text;
  const count = modelFileCount(text.slice(offset));
  if (!count) return text;
  const display = text.slice(0, offset);
  const message = messageFiles(display);
  const references = new Set([
    ...message.files.map(({ reference }) => fileKey(reference)),
    ...fileMentions(quotedMessage(message.text).text).map(({ reference }) => fileKey(reference)),
  ]);
  return references.size === count ? display : text;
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
