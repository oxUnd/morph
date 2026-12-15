import remarkGfm from "remark-gfm";
import remarkParse from "remark-parse";
import { unified } from "unified";
import { msg } from "@/i18n";
import { type FileReference, fileKey, fileReference } from "./files";

interface MarkdownNode {
  type: string;
  url?: string;
  identifier?: string;
  alt?: string | null;
  children?: MarkdownNode[];
}

export interface ResponseFile {
  reference: FileReference;
  label: string;
  image: boolean;
}

export function responseFiles(content: string): ResponseFile[] {
  const tree = unified().use(remarkParse).use(remarkGfm).parse(content);
  const pending: MarkdownNode[] = [tree];
  const nodes: MarkdownNode[] = [];
  const definitions = new Map<string, string>();
  while (pending.length) {
    const node = pending.pop();
    if (!node) break;
    nodes.push(node);
    if (node.children) {
      for (let index = node.children.length - 1; index >= 0; index--) {
        const child = node.children[index];
        if (child) pending.push(child);
      }
    }
    if (
      node.type === "definition" &&
      node.identifier &&
      node.url &&
      !definitions.has(node.identifier)
    )
      definitions.set(node.identifier, node.url);
  }
  const files = new Map<string, ResponseFile>();
  for (const node of nodes) {
    if (!["image", "link", "imageReference", "linkReference"].includes(node.type)) continue;
    const url = node.url ?? definitions.get(node.identifier ?? "");
    const reference = url && fileReference(url);
    if (!reference) continue;
    const key = fileKey(reference);
    const image = node.type === "image" || node.type === "imageReference";
    const previous = files.get(key);
    files.set(key, {
      reference,
      label: image ? node.alt || msg("common.image") : (previous?.label ?? msg("common.file")),
      image: image || !!previous?.image,
    });
  }
  return [...files.values()];
}
