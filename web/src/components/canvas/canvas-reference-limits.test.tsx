import { render, screen } from "@testing-library/react";
import { expect, it } from "vitest";
import type { CanvasItem } from "@/lib/canvas";
import { ReferenceMeter, referenceUsage } from "./canvas-reference-limits";

const inputs = ["image", "video", "video"].map(
  (modality) => ({ kind: "generation", modality }) as CanvasItem,
);
const controls = {
  max_reference_images: 1,
  max_reference_videos: 2,
  max_reference_audios: 0,
  max_total_references: 3,
  reference_video_min_seconds: 2,
  reference_video_max_seconds: 15,
  reference_video_total_seconds: 15,
  sizes: [],
  durations: [],
  default_size: "",
  duration_mode: "none" as const,
  default_duration: 0,
  min_duration: 0,
  max_duration: 0,
};
it("keeps all selections visible across model changes and blocks the full kind", () => {
  const usage = referenceUsage(controls, inputs);
  expect(usage?.blocked(inputs[0])).toBe(true);
  const view = render(<ReferenceMeter usage={usage} />);
  expect(screen.getByText("Video 2/2")).toBeTruthy();
  expect(screen.getByText(/2–15s each/)).toBeTruthy();
  view.rerender(
    <ReferenceMeter usage={referenceUsage({ ...controls, max_reference_videos: 1 }, inputs)} />,
  );
  expect(screen.getByRole("alert").textContent).toContain("Remove 1 video");
  expect(screen.getByText("Video 2/1")).toBeTruthy();
  expect(inputs).toHaveLength(3);
});
it("enforces combined limits independently of individual limits", () => {
  const usage = referenceUsage({ ...controls, max_total_references: 2 }, inputs.slice(0, 2));
  expect(usage?.blocked(inputs[2])).toBe(true);
  expect(referenceUsage({ ...controls, max_total_references: 2 }, inputs)?.error).toContain(
    "Remove 1 reference",
  );
  expect(referenceUsage(controls, inputs.slice(0, 1))?.blocked(inputs[1])).toBe(false);
});
