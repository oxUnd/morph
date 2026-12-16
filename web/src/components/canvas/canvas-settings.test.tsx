import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { fireEvent, render, screen, waitFor } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { afterEach, describe, expect, it, vi } from "vitest";
import { api } from "@/lib/api";
import type { CanvasGeneration } from "@/lib/canvas-creative";
import { CanvasCreativeSettings } from "./canvas-settings";

type Controls = NonNullable<
  Awaited<ReturnType<typeof api.canvasModels>>["model_catalog"]["image"][number]["controls"]
>;
const imageControls: Controls = {
  sizes: [
    { value: "2048x2048", label: "Square (1:1) - 2048 x 2048" },
    { value: "1584x2816", label: "Mobile portrait (9:16) - 1584 x 2816" },
  ],
  default_size: "2048x2048",
  durations: [],
  duration_mode: "none",
  default_duration: 0,
  min_duration: 0,
  max_duration: 0,
};
const videoControls: Controls = {
  sizes: [
    { value: "480p", label: "480p - smaller file" },
    { value: "720p", label: "720p - recommended" },
  ],
  default_size: "720p",
  durations: [5, 10, 15],
  duration_mode: "exact",
  default_duration: 5,
  min_duration: 4,
  max_duration: 15,
};
const audioControls: Controls = {
  sizes: [],
  default_size: "",
  durations: [10, 30, 60, 120, 180, 360],
  duration_mode: "target",
  default_duration: 0,
  min_duration: 1,
  max_duration: 360,
};
const option = (key: string, model: string, seed = false, controls = imageControls) => ({
  key,
  model,
  provider: "volcengine",
  adapter: "volcengine-images",
  configured: true,
  seed,
  estimated_cost: 0.2,
  estimated_credits: 2,
  controls,
});

afterEach(() => vi.restoreAllMocks());

function setup(
  settings: CanvasGeneration["settings"] = {},
  modality: CanvasGeneration["modality"] = "image",
) {
  const onChange = vi.fn();
  render(
    <QueryClientProvider
      client={new QueryClient({ defaultOptions: { queries: { retry: false } } })}
    >
      <CanvasCreativeSettings
        sessionId="session"
        modality={modality}
        settings={settings}
        onChange={onChange}
        server
      />
    </QueryClientProvider>,
  );
  return onChange;
}

function catalog() {
  vi.spyOn(api, "canvasModels").mockResolvedValue({
    model_catalog: {
      text: [option("", "default-text"), option("reason", "reasoning-text")],
      image: [option("", "default-image", true), option("pro", "org/image.v2", true)],
      video: [option("", "default-video", false, videoControls)],
      audio: [option("", "audio-model", false, audioControls)],
    },
    media: [],
  });
}

async function openChoices(name: string) {
  const trigger = (await screen.findByRole("combobox", { name })) as HTMLButtonElement;
  await waitFor(() => expect(trigger.disabled).toBe(false));
  await userEvent.click(trigger);
}

async function choose(name: string, option: string) {
  await openChoices(name);
  await userEvent.click(await screen.findByRole("option", { name: option }));
}

describe("configured canvas model choices", () => {
  it("offers only configured options for the active modality and stores the alias", async () => {
    catalog();
    const change = setup();
    await openChoices("Generation model");
    await screen.findByRole("option", { name: "pro" });
    expect(screen.queryByRole("textbox", { name: "Generation model" })).toBeNull();
    expect(screen.queryByRole("option", { name: /reasoning-text/ })).toBeNull();
    await userEvent.click(screen.getByRole("option", { name: "pro" }));
    expect(change).toHaveBeenCalledWith({ model_key: "pro" });
  });

  it("requires an explicit configured choice for legacy raw names", async () => {
    catalog();
    const change = setup({ model: "unlisted-upstream", style: "Ink" });
    expect(screen.getByRole("status").textContent).toContain("Choose a model before running");
    await openChoices("Generation model");
    await screen.findByRole("option", { name: "pro" });
    await userEvent.click(screen.getByRole("option", { name: "pro" }));
    expect(change).toHaveBeenCalledWith({ model_key: "pro", style: "Ink" });
  });

  it("shows removed aliases without silently selecting the default", async () => {
    catalog();
    setup({ model_key: "removed" });
    await screen.findByText(/saved model is no longer a configured option/);
    expect(screen.getByRole("combobox", { name: "Generation model" }).textContent).toBe(
      "Choose a configured model",
    );
  });

  it("disables selection after a catalog error and permits an explicit retry", async () => {
    const request = vi.spyOn(api, "canvasModels").mockRejectedValue(new Error("offline"));
    setup();
    await screen.findByText(/Model options could not be loaded/);
    expect((screen.getByLabelText("Generation model") as HTMLButtonElement).disabled).toBe(true);
    fireEvent.click(screen.getByRole("button", { name: "Retry" }));
    await waitFor(() => expect(request).toHaveBeenCalledTimes(2));
    expect(screen.queryByRole("textbox", { name: "Generation model" })).toBeNull();
  });

  it("offers recognizable image formats and a result-count select instead of numeric inputs", async () => {
    catalog();
    const change = setup();
    await openChoices("Generation size");
    await screen.findByRole("option", { name: /Mobile portrait/ });
    expect(screen.getByRole("option", { name: "Model default · 2048 × 2048" })).toBeTruthy();
    expect(screen.queryByRole("textbox", { name: "Generation size" })).toBeNull();
    expect(screen.queryByLabelText("Generation duration")).toBeNull();
    expect(screen.queryByRole("spinbutton", { name: "Generation variant count" })).toBeNull();
    await userEvent.click(screen.getByRole("option", { name: /Mobile portrait/ }));
    expect(change).toHaveBeenCalledWith({ size: "1584x2816" });
    await choose("Generation variant count", "4 alternative results");
    expect(change).toHaveBeenCalledWith({ count: 4 });
  });

  it("removes a hidden image ratio while preserving the selected format and other settings", async () => {
    catalog();
    const settings = { size: "2048x2048", model_key: "pro", count: 2, seed: 42 };
    const change = setup({ ...settings, ratio: "16:9" });
    await screen.findByText(/Remove the old 16:9 ratio/);
    expect(change).not.toHaveBeenCalled();
    await userEvent.click(screen.getByRole("button", { name: "Remove old ratio" }));
    expect(change).toHaveBeenCalledWith(settings);
    await choose("Generation size", "Mobile portrait (9:16) - 1584 x 2816");
    expect(change).toHaveBeenLastCalledWith({ ...settings, size: "1584x2816" });
    await choose("Generation size", "Model default · 2048 × 2048");
    expect(change.mock.lastCall?.[0]).not.toHaveProperty("ratio");
  });

  it("keeps the video ratio when changing quality", async () => {
    catalog();
    const change = setup({ ratio: "16:9" }, "video");
    await choose("Generation size", "720p - recommended");
    expect(change).toHaveBeenCalledWith({ ratio: "16:9", size: "720p" });
  });

  it("restricts video quality and duration to the selected model with an explicit recommendation", async () => {
    catalog();
    const change = setup({}, "video");
    await openChoices("Generation size");
    await screen.findByRole("option", { name: "720p - recommended" });
    expect(screen.getByRole("option", { name: "Model default · 720p" })).toBeTruthy();
    expect(screen.queryByRole("option", { name: /1080p/ })).toBeNull();
    expect(screen.queryByRole("option", { name: "30 seconds" })).toBeNull();
    expect(screen.getByText("This model supports 4-15 seconds.")).toBeTruthy();
    await userEvent.keyboard("{Escape}");
    expect(screen.getByText("Model default · 5 seconds")).toBeTruthy();
    await choose("Generation duration", "10 seconds");
    expect(change).toHaveBeenCalledWith({ duration: 10 });
  });

  it("hides picture size for audio and describes its approximate target length", async () => {
    catalog();
    setup({}, "audio");
    await openChoices("Generation duration");
    await screen.findByRole("option", { name: "6 minutes" });
    expect(screen.queryByLabelText("Generation size")).toBeNull();
    expect(screen.getByText(/Final length may vary/)).toBeTruthy();
    expect(screen.getByRole("option", { name: "Automatic - follow the script" })).toBeTruthy();
  });

  it("clears obsolete parameters when changing models and offers recovery for saved unsupported settings", async () => {
    catalog();
    const change = setup({ size: "4k", duration: 120, count: 2, ratio: "16:9" });
    await screen.findByText(/Saved settings are not supported/);
    fireEvent.click(screen.getByRole("button", { name: "Use recommended settings" }));
    expect(change).toHaveBeenCalledWith({ size: undefined, duration: undefined, count: 2 });
    await choose("Generation model", "pro");
    expect(change).toHaveBeenCalledWith({ model_key: "pro", count: 2 });
  });
});
