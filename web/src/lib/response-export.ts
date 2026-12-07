import { api } from "./api";
import { fileKey, PREVIEW_MAX_BYTES } from "./files";
import { responseFiles } from "./response-files";
import { responseHtml } from "./response-markdown";

function dataUrl(blob: Blob): Promise<string> {
  return new Promise((resolve, reject) => {
    const reader = new FileReader();
    reader.onload = () => resolve(String(reader.result));
    reader.onerror = () => reject(new Error("Could not read the image for export."));
    reader.readAsDataURL(blob);
  });
}

export async function exportResponse(sessionId: string, content: string, includeImages: boolean) {
  const images = new Map<string, string>();
  if (includeImages) {
    const files = responseFiles(content).filter((file) => file.image);
    if (files.length > 16) throw new Error("Export supports up to 16 images per response.");
    let total = 0;
    for (const { reference } of files) {
      const file = await api.fileMeta(sessionId, reference);
      if (!/^image\/(png|jpeg|gif|webp)$/.test(file.mime))
        throw new Error(
          "Image export supports PNG, JPEG, GIF and WebP. Export text only for other formats.",
        );
      if (file.size_bytes > PREVIEW_MAX_BYTES || total + file.size_bytes > 16 * 1024 * 1024)
        throw new Error("Image export is limited to 8 MiB per image and 16 MiB total.");
      const blob = await api.fileContent(sessionId, reference, true);
      if (blob.size > PREVIEW_MAX_BYTES || total + blob.size > 16 * 1024 * 1024)
        throw new Error("The images exceed the export size limit.");
      if (!/^image\/(png|jpeg|gif|webp)$/.test(blob.type))
        throw new Error("The image format changed. Try a text-only export.");
      total += blob.size;
      images.set(fileKey(reference), await dataUrl(blob));
    }
  }
  return responseHtml(content, images);
}

export function downloadResponse(html: string) {
  const url = URL.createObjectURL(new Blob([html], { type: "text/html;charset=utf-8" }));
  const link = document.createElement("a");
  link.href = url;
  link.download = "morph-response.html";
  link.click();
  window.setTimeout(() => URL.revokeObjectURL(url), 1000);
}
