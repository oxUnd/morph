import { msg } from "@/i18n";
import { type FileReference, fileKey, fileReference, PREVIEW_MAX_BYTES } from "./files";

// A sandbox without allow-same-origin cannot reliably fetch the parent page's
// blob URLs. Keep the resolved bytes inside the isolated document instead.
function dataUrl(blob: Blob): Promise<string> {
  return new Promise((resolve, reject) => {
    const reader = new FileReader();
    reader.onload = () => resolve(String(reader.result));
    reader.onerror = () => reject(reader.error);
    reader.readAsDataURL(blob);
  });
}

/* All local dependencies use the file protocol. No credentials enter the frame. */
export async function prepareHtmlPreview(
  html: string,
  base: FileReference,
  load: (reference: FileReference) => Promise<Blob>,
  surface: "files" | "canvas" = "files",
): Promise<string> {
  const document = new DOMParser().parseFromString(html, "text/html");
  const resources = new Map<string, { url: string; size: number }>();
  const directory = base.path.slice(0, base.path.lastIndexOf("/") + 1);
  let bytes = 0;
  async function resource(
    value: string,
    parent: FileReference,
    depth = 0,
    ancestry: string[] = [],
  ): Promise<string> {
    // Canvas cards can be visible without the user opening the file. Resolve
    // only relative assets inside this page's folder, never other mounts or APIs.
    if (surface === "canvas" && /^(?:[a-z][\w+.-]*:|\/)/i.test(value.trim())) {
      return value.startsWith("data:") ? value : "";
    }
    const reference = fileReference(value, parent);
    if (!reference) return value;
    if (
      surface === "canvas" &&
      (reference.root !== base.root || !reference.path.startsWith(directory))
    )
      return "";
    const key = fileKey(reference);
    if (ancestry.includes(key)) throw new Error(msg("common.previewContainsCyclicStylesheets"));
    if (depth > 4) throw new Error(msg("common.previewHasTooManyDependencies"));
    const cached = resources.get(key);
    if (cached) {
      // Repeated references duplicate the embedded bytes, including nested CSS.
      bytes += cached.size;
      if (bytes > 32 * 1024 * 1024) throw new Error(msg("common.previewDependenciesExceed32MB"));
      return cached.url;
    }
    if (resources.size + ancestry.length >= 64)
      throw new Error(msg("common.previewHasTooManyDependencies"));
    const blob = await load(reference);
    const before = bytes;
    bytes += blob.size;
    if (blob.size > PREVIEW_MAX_BYTES || bytes > 32 * 1024 * 1024)
      throw new Error(msg("common.previewDependenciesExceed32MB"));
    const asset = blob.type.startsWith("text/css")
      ? new Blob([await css(await blob.text(), reference, depth + 1, [...ancestry, key])], {
          type: "text/css",
        })
      : blob;
    const url = await dataUrl(asset);
    resources.set(key, { url, size: bytes - before });
    return url;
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
  if (surface === "canvas") {
    const policy = document.createElement("meta");
    policy.httpEquiv = "Content-Security-Policy";
    policy.content = [
      "default-src 'none'",
      "base-uri 'none'",
      "form-action 'none'",
      "img-src blob: data:",
      "media-src blob: data:",
      "font-src blob: data:",
      "style-src 'unsafe-inline' blob: data:",
      "script-src 'unsafe-inline' data:",
    ].join("; ");
    document.head.prepend(policy);
    for (const link of document.querySelectorAll("a, area")) {
      if (!link.getAttribute("href")?.startsWith("#")) link.removeAttribute("href");
      link.removeAttribute("target");
    }
    return `<!doctype html>${document.documentElement.outerHTML}`;
  }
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
