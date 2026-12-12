import { cleanup } from "@testing-library/react";
import { afterEach } from "vitest";

/* jsdom has no pointer capture or scrolling layout; browser checks cover geometry. */
Element.prototype.hasPointerCapture ??= () => false;
Element.prototype.scrollIntoView ??= () => {};

afterEach(() => {
  cleanup();
});
