import { msg } from "@/i18n";
import { type CanvasDocument, type CanvasItem, canvasSelection } from "./canvas";
import {
  canvasBoardItems,
  canvasReferenceLabel,
  currentVersion,
  generationVersions,
  sameCanvasFile,
  versionFile,
} from "./canvas-creative";
import {
  CANVAS_AGENT_INSTRUCTIONS,
  CANVAS_GENERATION_END,
  CANVAS_REFERENCE_PREFIX,
} from "./canvas-selection";
import { fileMentions } from "./file-mentions";
import {
  type FileReference,
  fileReference,
  fileUri,
  hasUnsafeResourceCharacters,
  type ManagedFile,
} from "./files";

export interface InputResource {
  uri: string;
  name: string;
  kind: "file" | "note" | "generation" | "frame" | "canvas" | "template";
  file?: ManagedFile;
  count?: number;
  media?: ManagedFile[];
}
export interface DraftResource {
  id: string;
  resource: InputResource;
}
export interface CanvasReference {
  session: string;
  item?: string;
  template?: string;
  version?: string;
}

export function canvasReference(uri: string, session = ""): CanvasReference | null {
  if (
    !(uri.startsWith("morph-canvas://") || uri.startsWith("canvas://")) ||
    uri.length > 16000 ||
    uri.includes("#")
  )
    return null;
  try {
    const [address, query, extra] = uri
      .slice(uri.startsWith("morph-canvas://") ? 15 : 9)
      .split("?");
    if (!address || extra !== undefined) return null;
    const parts = address.split("/").map(decodeURIComponent);
    if (
      parts.some(
        (part) =>
          !part ||
          part.length > 200 ||
          part.includes("/") ||
          hasUnsafeResourceCharacters(part) ||
          part === "." ||
          part === "..",
      )
    )
      return null;
    let result: CanvasReference;
    if (parts.length === 1 && parts[0] !== "current" && !parts[0].startsWith("ses_"))
      result = { session, item: parts[0] };
    else {
      result = { session: parts[0] === "current" ? session : parts[0] };
      if (parts[1] === "templates" && (parts.length === 3 || parts.length === 4)) {
        result.template = parts[2];
        result.item = parts[3];
      } else if (parts.length === 2) result.item = parts[1];
      else if (parts.length !== 1) return null;
    }
    if (!result.session) return null;
    if (query !== undefined) {
      if (!query.startsWith("version=") || query.includes("&")) return null;
      const version = decodeURIComponent(query.slice(8));
      if (
        !version ||
        version.length > 200 ||
        version.includes("/") ||
        hasUnsafeResourceCharacters(version)
      )
        return null;
      result.version = version;
    }
    return result;
  } catch {
    return null;
  }
}

export function canvasUri(reference: CanvasReference) {
  return `morph-canvas://${encodeURIComponent(reference.session)}${reference.template ? `/templates/${encodeURIComponent(reference.template)}` : ""}${reference.item ? `/${encodeURIComponent(reference.item)}` : ""}${reference.version ? `?version=${encodeURIComponent(reference.version)}` : ""}`;
}
export function fileResource(file: ManagedFile): InputResource {
  return { uri: fileUri(file), name: file.name, kind: "file", file };
}
export function resourceMention(resource: InputResource) {
  const label = resource.name.replace(/[\\[\]\r\n]/g, (value) =>
    value === "\n" || value === "\r" ? " " : `\\${value}`,
  );
  return `[@${label}](${resource.uri.replace(/[()]/g, (value) => (value === "(" ? "%28" : "%29"))})`;
}
export function resourceMentions(text: string, session = "") {
  const mentions: {
    start: number;
    end: number;
    name: string;
    raw: string;
    reference: FileReference;
    resource: InputResource;
  }[] = fileMentions(text).map((mention) => ({
    ...mention,
    resource: { uri: fileUri(mention.reference), name: mention.name, kind: "file" as const },
  }));
  for (const match of text.matchAll(
    /\[@((?:\\.|[^\]\\\r\n])+)\]\(((?:morph-canvas|canvas):\/\/[^\s)]+)\)|(?:^|[\s，。；：（(])(@(?:morph-canvas|canvas):\/\/[^\s<>"[\]()，。；：]+)/gu,
  )) {
    const uri = match[2] ?? match[3]?.slice(1);
    if (!uri) continue;
    const reference = canvasReference(uri, session || "current");
    if (!reference) continue;
    const raw = match[3] ?? match[0];
    const start = match.index + (match[3] ? match[0].indexOf(raw) : 0);
    const name =
      match[1]?.replace(/\\([\\[\]])/g, "$1") ??
      reference.item ??
      (reference.template ? msg("chat.canvasTemplate") : msg("common.entireCanvas"));
    mentions.push({
      start,
      end: start + raw.length,
      name,
      raw,
      reference: { path: "" },
      resource: {
        uri: canvasUri(reference),
        name,
        kind: reference.template ? "template" : reference.item ? "generation" : "canvas",
      },
    });
  }
  return mentions.sort((a, b) => a.start - b.start);
}

export function canvasInputResources(
  document: CanvasDocument,
  session: string,
  selected?: CanvasItem[],
): InputResource[] {
  const visible = canvasBoardItems(document);
  const items = selected ?? visible;
  const frames = items.filter((item) => item.kind === "frame");
  const contained = canvasSelection(
    document.items,
    frames.map((item) => item.id),
  );
  function mediaFor(scope: CanvasItem[]) {
    const media: ManagedFile[] = [];
    for (const item of scope) {
      const version = item.kind === "generation" ? currentVersion(document, item) : undefined;
      const file = item.kind === "file" ? item.file : versionFile(document, version)?.file;
      if (selected && version?.file_id && !file)
        throw new Error(
          msg("canvas.theSelectedResultForIsUnavailableRestoreIt", {
            0: canvasReferenceLabel(item),
          }),
        );
      if (file && !media.some((other) => sameCanvasFile(file, other))) media.push(file);
    }
    return media;
  }
  return items
    .filter(
      (item) =>
        !selected ||
        !contained.has(item.id) ||
        frames.some((frame) => frame.id === item.id && (!item.group || !contained.has(item.group))),
    )
    .map((item) => {
      const generator =
        item.kind === "file"
          ? document.items.find(
              (node) =>
                node.kind === "generation" &&
                generationVersions(document, node).some((version) => version.file_id === item.id),
            )
          : undefined;
      const owner = generator ?? document.items.find((node) => node.id === item.id);
      const version =
        item.kind === "generation"
          ? currentVersion(document, item)
          : item.kind === "note" && owner?.kind === "generation"
            ? (generationVersions(document, owner).find(
                (version) => version.text === item.text && version.id === owner.final_version,
              ) ??
              generationVersions(document, owner).find((version) => version.text === item.text))
            : item.kind === "file" && owner?.kind === "generation"
              ? generationVersions(document, owner).find((version) => version.file_id === item.id)
              : undefined;
      const file =
        item.kind === "file"
          ? item.file
          : item.kind === "generation"
            ? versionFile(document, version)?.file
            : undefined;
      return {
        uri: canvasUri({
          session,
          item: version && owner?.kind === "generation" ? owner.id : item.id,
          version: version?.id,
        }),
        name: canvasReferenceLabel(item.kind === "file" ? item : (owner ?? item)).slice(0, 200),
        kind: version && owner?.kind === "generation" ? "generation" : item.kind,
        file,
        media: mediaFor(
          item.kind === "frame"
            ? visible.filter((child) => canvasSelection(document.items, [item.id]).has(child.id))
            : [item],
        ),
        count:
          item.kind === "frame"
            ? visible.filter(
                (child) =>
                  child.id !== item.id && canvasSelection(document.items, [item.id]).has(child.id),
              ).length
            : undefined,
      };
    });
}

const separator = "\n\nAttached resources:\n";
export function messageWithResources(text: string, resources: DraftResource[]) {
  if (!resources.length) return text;
  return (
    (text.trim() || "Use the attached resources.") +
    separator +
    resources
      .map(
        ({ resource }) =>
          `- ${resourceMention(resource)} · ${resource.kind}${resource.count !== undefined ? ` · ${resource.count} cards` : ""}`,
      )
      .join("\n")
  );
}

export const FILE_MODEL_CONTEXT = "\n\nAttached local files for file and media tools:\n";

export function modelFileCount(tail: string) {
  if (!tail.startsWith(FILE_MODEL_CONTEXT)) return 0;
  try {
    const files: unknown = JSON.parse(tail.slice(FILE_MODEL_CONTEXT.length));
    return Array.isArray(files) &&
      files.every((file) => file && typeof file.path === "string" && typeof file.mime === "string")
      ? files.length
      : 0;
  } catch {
    return 0;
  }
}

function legacyGenerationDisplay(text: string) {
  const header =
    /^Run this (text|image|audio|video) generation step using the configured \1 model and normal tool permissions\.\n\nRequested result:\n/.exec(
      text,
    );
  if (!header) return text;
  const end = text.lastIndexOf(`\n\n${CANVAS_GENERATION_END}`);
  if (end <= header[0].length) return text;
  const tail = text.slice(end + 2 + CANVAS_GENERATION_END.length);
  if (tail && !modelFileCount(tail)) return text;
  const body = text.slice(header[0].length, end);
  const context = body.search(
    /\n\n(?:Revise the selected previous result according to the requested direction\.|Requested size: |Requested duration: |Connected input text:\n)/,
  );
  return context < 0 ? body : body.slice(0, context);
}

const agentInstructions = `\n\n${CANVAS_AGENT_INSTRUCTIONS}`;
const agentReferences = `${agentInstructions}\n\n${CANVAS_REFERENCE_PREFIX}`;

function agentTaskResources(text: string, session: string) {
  // The input Markdown can itself contain attachment delimiters. Identify the
  // task envelope before looking for ordinary Chat attachments in its body.
  const taskStart = text.indexOf(agentReferences);
  if (taskStart > 0) return legacyCanvasResources(text, session, taskStart);
  if (text.endsWith(agentInstructions))
    return { text: text.slice(0, -agentInstructions.length).trimEnd(), resources: [] };
}

export function messageResources(text: string, session = "") {
  const task = agentTaskResources(text, session || "current");
  if (task) return task;
  const start = text.lastIndexOf(separator);
  if (start < 0) return legacyCanvasResources(text, session);
  const block = text.slice(start + separator.length);
  const lines = block.split("\n");
  const resources: InputResource[] = [];
  for (const line of lines) {
    const mention = resourceMentions(line.slice(2), session)[0];
    const suffix = mention ? line.slice(2 + mention.end) : "";
    const metadata = /^ · (file|note|generation|frame|canvas|template)(?: · (\d+) cards)?$/.exec(
      suffix,
    );
    if (!line.startsWith("- ") || !mention || (suffix && !metadata))
      return { text, resources: [] as InputResource[] };
    resources.push({
      ...mention.resource,
      kind: (metadata?.[1] as InputResource["kind"]) ?? mention.resource.kind,
      count: metadata?.[2] ? Number(metadata[2]) : undefined,
    });
  }
  return { text: text.slice(0, start), resources };
}

function legacyCanvasResources(text: string, session: string, taskStart = -1) {
  const unchanged = { text, resources: [] as InputResource[] };
  const start = taskStart >= 0 ? taskStart : text.indexOf(CANVAS_REFERENCE_PREFIX);
  if (!session || start < 0) return unchanged;
  const begin = start + (taskStart >= 0 ? agentReferences.length : CANVAS_REFERENCE_PREFIX.length);
  if (text[begin] !== "[") return unchanged;
  let depth = 0,
    quoted = false,
    escaped = false;
  for (let end = begin; end < text.length; end++) {
    const character = text[end];
    if (quoted) {
      if (escaped) escaped = false;
      else if (character === "\\") escaped = true;
      else if (character === '"') quoted = false;
      continue;
    }
    if (character === '"') {
      quoted = true;
      continue;
    }
    if (character === "[" || character === "{") depth++;
    if (character === "]" || character === "}") depth--;
    if (depth) continue;
    try {
      const value: unknown = JSON.parse(text.slice(begin, end + 1));
      if (
        !Array.isArray(value) ||
        !value.length ||
        value.some(
          (entry) =>
            !entry ||
            typeof entry.node_id !== "string" ||
            typeof entry.name !== "string" ||
            !["file", "note", "generation", "frame"].includes(entry.kind),
        )
      )
        return unchanged;
      const resources: InputResource[] = value.map((entry) => ({
        uri: canvasUri({
          session,
          item: entry.node_id,
          version:
            entry.kind === "generation" && typeof entry.version_id === "string"
              ? entry.version_id
              : undefined,
        }),
        name: entry.name.slice(0, 200),
        kind: entry.kind,
      }));
      // Ask Agent appends only model context after the instruction. Older
      // manual selections can instead have user-authored text after the list.
      if (taskStart >= 0) {
        const tail = text.slice(end + 1);
        if (
          tail &&
          !modelFileCount(tail) &&
          !value.some((entry) =>
            tail.startsWith(
              `\n\nCanvas text ${JSON.stringify({ node_id: entry.node_id, version_id: entry.version_id })}:\n`,
            ),
          )
        )
          return unchanged;
        return { text: text.slice(0, taskStart).trimEnd(), resources };
      }
      const labels = new Map(value.map((entry) => [entry.node_id, entry.name]));
      const tail = text
        .slice(end + 1)
        .replace(/Canvas text (\{[^\n]*\}):\n/g, (whole, metadata: string) => {
          try {
            const entry = JSON.parse(metadata);
            return labels.has(entry.node_id) ? `${labels.get(entry.node_id)}:\n` : whole;
          } catch {
            return whole;
          }
        });
      return {
        text: [text.slice(0, start).trimEnd(), tail.trimStart()].filter(Boolean).join("\n\n"),
        resources,
      };
    } catch {
      return unchanged;
    }
  }
  return unchanged;
}

export function resourceFile(uri: string) {
  return uri.startsWith("files://") || uri.startsWith("morph-file://") ? fileReference(uri) : null;
}

export const RESOURCE_MODEL_CONTEXT =
  "\n\nAttached resource references (reference inputs only; edit originals only when explicitly requested; generation runs only through Chat):\n";
export function resourceMessageDisplay(text: string) {
  const generation = legacyGenerationDisplay(text);
  if (generation !== text) return generation;
  // Normalize before merging live and saved turns. Only the latter may have
  // server-resolved file paths. Bind "current" when rendering in the owner.
  const task = agentTaskResources(text, "current");
  if (task)
    return messageWithResources(
      task.text,
      task.resources.map((resource) => ({ id: resource.uri, resource })),
    );
  const start = text.lastIndexOf(RESOURCE_MODEL_CONTEXT);
  if (start < 0) return text;
  const payload = text.slice(start + RESOURCE_MODEL_CONTEXT.length);
  const files = payload.indexOf(FILE_MODEL_CONTEXT);
  try {
    const value: unknown = JSON.parse(files < 0 ? payload : payload.slice(0, files));
    if (!Array.isArray(value) || value.length > 64 || !value.length) return text;
    const resources: InputResource[] = [];
    const kinds = new Set(["file", "note", "generation", "frame", "canvas", "template"]);
    for (const entry of value) {
      if (
        !entry ||
        typeof entry.uri !== "string" ||
        typeof entry.name !== "string" ||
        !kinds.has(entry.kind) ||
        (!resourceFile(entry.uri) && !canvasReference(entry.uri, "current"))
      )
        return text;
      resources.push({
        uri: entry.uri,
        name: entry.name,
        kind: entry.kind,
        count: typeof entry.count === "number" ? entry.count : undefined,
      });
    }
    if (files >= 0 && !modelFileCount(payload.slice(files))) return text;
    const display = messageResources(text.slice(0, start));
    const merged = new Map(display.resources.map((resource) => [resource.uri, resource]));
    const inline = resourceMentions(display.text);
    for (const resource of resources) {
      const reference = canvasReference(resource.uri, "current");
      const mentioned = inline.some(
        (mention) =>
          mention.resource.uri === resource.uri ||
          (reference?.item &&
            canvasReference(mention.resource.uri, "current")?.item === reference.item),
      );
      if (!merged.has(resource.uri) && !mentioned) merged.set(resource.uri, resource);
    }
    return messageWithResources(
      display.text,
      [...merged.values()].map((resource) => ({ id: resource.uri, resource })),
    );
  } catch {
    return text;
  }
}
