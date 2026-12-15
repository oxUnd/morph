import { msg } from "@/i18n";
export function canvasRequest<T>(request: Promise<T>, signal: AbortSignal): Promise<T> {
  return new Promise((resolve, reject) => {
    const abort = () =>
      reject(signal.reason ?? new DOMException(msg("common.cancelled"), "AbortError"));
    if (signal.aborted) abort();
    else signal.addEventListener("abort", abort, { once: true });
    request.then(resolve, reject).finally(() => signal.removeEventListener("abort", abort));
  });
}

export function canvasDeadline(parent: AbortSignal, milliseconds = 15 * 60_000) {
  const controller = new AbortController();
  const abort = () => controller.abort(parent.reason);
  const timer = setTimeout(
    () =>
      controller.abort(
        new Error(
          milliseconds === 15 * 60_000
            ? msg("canvas.theGenerationStepExceededIts15MinuteDeadline")
            : msg("canvas.theCanvasRequestExceededIts30SecondDeadline"),
        ),
      ),
    milliseconds,
  );
  if (parent.aborted) abort();
  else parent.addEventListener("abort", abort, { once: true });
  return {
    signal: controller.signal,
    dispose: () => {
      clearTimeout(timer);
      parent.removeEventListener("abort", abort);
    },
  };
}
