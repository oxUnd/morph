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
  for (const match of text.matchAll(
    /\[@((?:\\.|[^\]\\\r\n])+)\]\(((?:morph-file|files):\/\/[^\s)]+)\)/g,
  )) {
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
  for (const match of text.matchAll(
    /(?:^|[\s，。；：（(])(@(?:morph-file|files):\/\/[^\s<>"[\]()，。；：]+)/gu,
  )) {
    const raw = match[1];
    const start = match.index + match[0].indexOf(raw);
    const reference = fileReference(raw.slice(1));
    if (
      reference?.path &&
      !mentions.some((mention) => start >= mention.start && start < mention.end)
    )
      mentions.push({
        start,
        end: start + raw.length,
        name: reference.path.split("/").at(-1) ?? reference.path,
        reference,
        raw,
      });
  }
  mentions.sort((a, b) => a.start - b.start);
  return mentions;
}

export function fileMentionQuery(text: string, caret: number) {
  const match = /(?:^|[\s，。；：（(])@([^\n@[\]()]{0,16000})$/u.exec(text.slice(0, caret));
  return match
    ? { query: match[1] ?? "", start: caret - (match[1]?.length ?? 0) - 1, end: caret }
    : null;
}
