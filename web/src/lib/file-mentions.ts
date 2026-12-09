import { type FileReference, fileReference, fileUri } from "./files";

export interface FileMention {
  start: number;
  end: number;
  name: string;
  reference: FileReference;
  raw: string;
}

export function fileMention(name: string, reference: FileReference): string {
  const label = name.replace(/[\\[\]\r\n]/g, (value) =>
    value === "\n" || value === "\r" ? " " : `\\${value}`,
  );
  return `[@${label}](${fileUri(reference).replace(/[()]/g, (value) => (value === "(" ? "%28" : "%29"))})`;
}

export function fileMentions(text: string): FileMention[] {
  const mentions: FileMention[] = [];
  for (const match of text.matchAll(/\[@((?:\\.|[^\]\\\r\n])+)\]\((morph-file:\/\/[^\s)]+)\)/g)) {
    const reference = fileReference(match[2] ?? "");
    if (reference?.path)
      mentions.push({
        start: match.index,
        end: match.index + match[0].length,
        name: (match[1] ?? "").replace(/\\([\\[\]])/g, "$1"),
        reference,
        raw: match[0],
      });
  }
  return mentions;
}

export function fileMentionQuery(text: string, caret: number) {
  const match = /(?:^|[\s，。；：（(])@([^\n@[\]()]{0,120})$/u.exec(text.slice(0, caret));
  return match
    ? { query: match[1] ?? "", start: caret - (match[1]?.length ?? 0) - 1, end: caret }
    : null;
}
