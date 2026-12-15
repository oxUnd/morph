import { msg } from "@/i18n";
import { type FileReference, fileKey, fileReference, PREVIEW_MAX_BYTES } from "./files";

/* All local dependencies use the file protocol. No credentials enter the frame. */
export async function prepareHtmlPreview(
  html: string,
  base: FileReference,
  load: (reference: FileReference) => Promise<Blob>,
  ownUrl: (blob: Blob) => string,
): Promise<string> {
  const document = new DOMParser().parseFromString(html, "text/html");
  const resources = new Map<string, Promise<string>>();
  let bytes = 0;
  async function resource(
    value: string,
    parent: FileReference,
    depth = 0,
    ancestry: string[] = [],
  ): Promise<string> {
    const reference = fileReference(value, parent);
    if (!reference) return value;
    const key = fileKey(reference);
    if (ancestry.includes(key)) throw new Error(msg("common.previewContainsCyclicStylesheets"));
    if (depth > 4) throw new Error(msg("common.previewHasTooManyDependencies"));
    let pending = resources.get(key);
    if (!pending) {
      if (resources.size >= 64) throw new Error(msg("common.previewHasTooManyDependencies"));
      pending = (async () => {
        const blob = await load(reference);
        bytes += blob.size;
        if (blob.size > PREVIEW_MAX_BYTES || bytes > 32 * 1024 * 1024)
          throw new Error(msg("common.previewDependenciesExceed32MB"));
        if (blob.type.startsWith("text/css")) {
          return ownUrl(
            new Blob([await css(await blob.text(), reference, depth + 1, [...ancestry, key])], {
              type: "text/css",
            }),
          );
        }
        return ownUrl(blob);
      })();
      resources.set(key, pending);
    }
    return pending;
  }
  async function css(
    text: string,
    parent: FileReference,
    depth = 0,
    ancestry: string[] = [],
  ): Promise<string> {
    const matches = [...text.matchAll(/url\(\s*["']?([^"')]+)["']?\s*\)/g)];
    for (const match of matches) {
      const value = match[1]?.trim();
      if (!value || value.startsWith("data:") || value.startsWith("#")) continue;
      text = text.replace(match[0], `url("${await resource(value, parent, depth, ancestry)}")`);
    }
    return text;
  }
  document.querySelectorAll("base, iframe, object, embed, meta[http-equiv]").forEach((node) => {
    node.remove();
  });
  for (const node of document.querySelectorAll("[src], link[href]")) {
    const attribute = node.hasAttribute("src") ? "src" : "href";
    const value = node.getAttribute(attribute) ?? "";
    node.setAttribute(attribute, await resource(value, base));
    // The prepared src handles a single image consistently across DPRs.
    node.removeAttribute("srcset");
    node.removeAttribute("integrity");
  }
  for (const node of document.querySelectorAll("style"))
    node.textContent = await css(node.textContent ?? "", base);
  for (const node of document.querySelectorAll("[style]"))
    node.setAttribute("style", await css(node.getAttribute("style") ?? "", base));
  for (const node of document.querySelectorAll("a[href]")) {
    const reference = fileReference(node.getAttribute("href") ?? "", base);
    if (reference) {
      node.setAttribute("data-morph-file", JSON.stringify(reference));
      node.setAttribute("href", "#");
    } else {
      node.setAttribute("target", "_blank");
      node.setAttribute("rel", "noreferrer");
    }
  }
  const bridge = document.createElement("script");
  bridge.textContent = `document.addEventListener("click", function(event) {
    var link = event.target.closest("[data-morph-file]");
    if (!link) return;
    event.preventDefault();
    parent.postMessage({type:"morph.open-file", file:JSON.parse(link.dataset.morphFile)}, "*");
  });`;
  document.body.append(bridge);
  return `<!doctype html>${document.documentElement.outerHTML}`;
}
