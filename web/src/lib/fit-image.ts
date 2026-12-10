export async function fitImage(
  source: CanvasImageSource,
  width: number,
  height: number,
  size: number,
): Promise<Blob> {
  if (width <= 0 || height <= 0 || width * height > 64_000_000)
    throw new Error("Image previews support up to 64 million pixels.");
  const scale = Math.min(1, size / Math.max(width, height));
  const canvas = new OffscreenCanvas(
    Math.max(1, Math.round(width * scale)),
    Math.max(1, Math.round(height * scale)),
  );
  const context = canvas.getContext("2d");
  if (!context) throw new Error("Image preview is unavailable in this browser.");
  context.fillStyle = "white";
  context.fillRect(0, 0, canvas.width, canvas.height);
  context.drawImage(source, 0, 0, canvas.width, canvas.height);
  return canvas.convertToBlob({ type: "image/jpeg", quality: 0.85 });
}
