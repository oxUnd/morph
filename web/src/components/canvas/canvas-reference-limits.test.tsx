import { render, screen } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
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
const sharedLimits = {
  ...controls,
  max_reference_audios: 2,
  reference_audio_min_seconds: 2,
  reference_audio_max_seconds: 15,
  reference_audio_total_seconds: 15,
};

it("keeps empty limits compact and reveals matching clip rules once for both types", async () => {
  render(<ReferenceMeter usage={referenceUsage(sharedLimits, [])} />);
  const toggle = screen.getByRole("button", { name: /Media limits 0\/3/ });
  expect(toggle.getAttribute("aria-expanded")).toBe("false");
  expect(screen.queryByText(/2–15s each/)).toBeNull();
  expect(screen.queryByText(/Image 0/)).toBeNull();
  toggle.focus();
  await userEvent.keyboard("{Enter}");
  expect(toggle.getAttribute("aria-expanded")).toBe("true");
  expect(screen.getByText("Image 0/1")).toBeTruthy();
  expect(screen.getByText("Video 0/2")).toBeTruthy();
  expect(screen.getByText("Audio 0/2")).toBeTruthy();
  expect(screen.getByText("Video and audio · 2–15s each, 15s total per type")).toBeTruthy();
  await userEvent.keyboard(" ");
  expect(screen.queryByText(/2–15s each/)).toBeNull();
});

it("shows only selected clip guidance by default and preserves model-specific differences", async () => {
  const limits = { ...sharedLimits, reference_video_edit_min_seconds: 4 };
  const view = render(<ReferenceMeter usage={referenceUsage(limits, [inputs[1]])} />);
  expect(screen.getByText("Video · 2–15s each, 15s total, edits ≥ 4s")).toBeTruthy();
  expect(screen.queryByText(/Audio ·/)).toBeNull();
  await userEvent.click(screen.getByRole("button", { name: /Media limits/ }));
  expect(screen.getByText("Audio · 2–15s each, 15s total")).toBeTruthy();
  expect(screen.getByText(/edits ≥ 4s/)).toBeTruthy();
  view.rerender(<ReferenceMeter usage={undefined} />);
  expect(screen.queryByRole("button")).toBeNull();
});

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

it("explains all required removals once when type and total limits overlap", () => {
  const choices = [...inputs, { kind: "generation", modality: "audio" } as CanvasItem];
  const reduced = { ...controls, max_reference_videos: 1, max_total_references: 2 };
  expect(referenceUsage(reduced, choices)?.error).toBe(
    "Remove 1 video reference and 1 audio reference or change model.",
  );
  expect(referenceUsage({ ...reduced, max_total_references: 1 }, inputs)?.error).toBe(
    "Remove 1 video reference and 1 more reference or change model.",
  );
});
