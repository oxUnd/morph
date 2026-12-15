import { msg } from "@/i18n";
import type { ArtifactData, SessionMessage } from "@/types/api";
import { api, isApiError } from "./api";
import { type FileReference, fileKey, type ManagedFile } from "./files";
import { responseFiles } from "./response-files";
import type { SessionView } from "./session-streams";
import type { StreamItem } from "./stream-reducer";
import { asRecord } from "./tool-output";
import { historyItems } from "./transcript";

function artifactFiles(value: unknown): FileReference[] {
  const files: FileReference[] = [];
  const result = asRecord(value);
  for (const source of [result, asRecord(result.data)]) {
    if (!Array.isArray(source.artifacts)) continue;
    for (const value of source.artifacts) {
      const artifact = asRecord(value);
      if (typeof artifact.path === "string" && artifact.path) files.push({ path: artifact.path });
    }
  }
  return files;
}

function transcriptFiles(items: StreamItem[]): FileReference[] {
  const files: FileReference[] = [];
  for (const item of items) {
    if (item.kind === "artifact") files.push({ path: "", artifact: item.artifact.id });
    else if (item.kind === "user" || item.kind === "final")
      files.push(...responseFiles(item.text).map((file) => file.reference));
    else if (item.kind === "tool") files.push(...artifactFiles(item.result));
  }
  return files;
}

export function sessionFileReferences(
  messages: SessionMessage[],
  artifacts: ArtifactData[],
  live?: SessionView,
): FileReference[] {
  const references = [
    ...(live?.files.map(({ file }) => file) ?? []),
    ...artifacts.map((artifact) => ({ path: "", artifact: artifact.id })),
    ...transcriptFiles(historyItems(messages)),
    ...messages.flatMap((message) =>
      message.role === "tool" ? artifactFiles(message.payload_json) : [],
    ),
    ...transcriptFiles(live?.state.items.slice(-100).reverse() ?? []),
  ];
  return [...new Map(references.map((reference) => [fileKey(reference), reference])).values()];
}

export interface SessionFilesCursor {
  artifactOffset: number | null;
  before?: number;
  historyDone: boolean;
  references: FileReference[];
  referenceOffset: number;
}

export interface SessionFilesPage {
  items: ManagedFile[];
  next: SessionFilesCursor | null;
}

export async function listSessionFiles(
  sessionId: string,
  live: SessionView | undefined,
  signal: AbortSignal,
  cursor?: SessionFilesCursor,
): Promise<SessionFilesPage> {
  let next: SessionFilesCursor = cursor ?? {
    artifactOffset: 0,
    historyDone: false,
    references: [],
    referenceOffset: 0,
  };
  if (next.referenceOffset >= next.references.length) {
    const [artifacts, messages] = await Promise.all([
      next.artifactOffset === null
        ? null
        : api.listArtifacts(sessionId, next.artifactOffset, signal),
      next.historyDone ? null : api.listFileMessages(sessionId, next.before, signal),
    ]);
    if (
      messages?.has_more &&
      (!messages.next_before_sequence ||
        (next.before !== undefined && messages.next_before_sequence >= next.before))
    )
      throw new Error(msg("common.couldNotLoadEarlierConversationFiles"));
    if (artifacts?.has_more && (!artifacts.limit || artifacts.offset !== next.artifactOffset))
      throw new Error(msg("common.couldNotLoadEarlierGeneratedFiles"));
    const references = [
      ...new Map(
        [
          ...sessionFileReferences([], [], cursor ? undefined : live),
          ...sessionFileReferences(messages?.items ?? [], artifacts?.items ?? []),
        ].map((reference) => [fileKey(reference), reference]),
      ).values(),
    ];
    next = {
      artifactOffset: artifacts?.has_more ? artifacts.offset + artifacts.limit : null,
      before: messages?.next_before_sequence,
      historyDone: !messages?.has_more,
      references,
      referenceOffset: 0,
    };
  }
  const end = Math.min(next.referenceOffset + 50, next.references.length);
  const files = new Map<string, ManagedFile>();
  for (let offset = next.referenceOffset; offset < end; offset += 6) {
    signal.throwIfAborted();
    const batch = await Promise.all(
      next.references.slice(offset, Math.min(end, offset + 6)).map(async (reference) => {
        try {
          return await api.fileMeta(sessionId, reference, signal);
        } catch (error) {
          if (isApiError(error) && [400, 403, 404].includes(error.status)) return null;
          throw error;
        }
      }),
    );
    for (const file of batch) {
      if (file?.type === "file") files.set(`${file.root}:${file.path}`, file);
    }
  }
  next = { ...next, referenceOffset: end };
  return {
    items: [...files.values()],
    next:
      end < next.references.length || next.artifactOffset !== null || !next.historyDone
        ? next
        : null,
  };
}
