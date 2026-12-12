import { computeCanvasLayout } from "./canvas-layout-engine";

self.onmessage = (event) => {
  try {
    self.postMessage({ result: computeCanvasLayout(event.data.document, event.data.selected) });
  } catch (error) {
    self.postMessage({ error: error instanceof Error ? error.message : "Canvas layout failed." });
  }
};
