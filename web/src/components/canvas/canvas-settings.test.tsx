import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { fireEvent, render, screen, waitFor } from "@testing-library/react";
import { afterEach, describe, expect, it, vi } from "vitest";
import { api } from "@/lib/api";
import type { CanvasGeneration } from "@/lib/canvas-creative";
import { CanvasCreativeSettings } from "./canvas-settings";

const option = (key: string, model: string, seed = false) => ({
  key,
  model,
  provider: "volcengine",
  adapter: "volcengine-images",
  configured: true,
  seed,
  estimated_cost: 0.2,
  estimated_credits: 2,
});

afterEach(() => vi.restoreAllMocks());

function setup(settings: CanvasGeneration["settings"] = {}, modality = "image" as const) {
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
      video: [option("", "default-video")],
      audio: [option("", "")],
    },
    media: [],
  });
}

describe("configured canvas model choices", () => {
  it("offers only configured options for the active modality and stores the alias", async () => {
    catalog();
    const change = setup();
    await screen.findByRole("option", { name: "pro · org/image.v2" });
    expect(screen.queryByRole("textbox", { name: "Generation model" })).toBeNull();
    expect(screen.queryByRole("option", { name: /reasoning-text/ })).toBeNull();
    fireEvent.change(screen.getByRole("combobox", { name: "Generation model" }), {
      target: { value: "pro" },
    });
    expect(change).toHaveBeenCalledWith({ model_key: "pro" });
  });

  it("requires an explicit configured choice for legacy raw names", async () => {
    catalog();
    const change = setup({ model: "unlisted-upstream", style: "Ink" });
    await screen.findByRole("option", { name: "pro · org/image.v2" });
    expect(screen.getByRole("status").textContent).toContain("Choose a model before running");
    fireEvent.change(screen.getByRole("combobox", { name: "Generation model" }), {
      target: { value: "pro" },
    });
    expect(change).toHaveBeenCalledWith({ model_key: "pro", style: "Ink" });
  });

  it("shows removed aliases without silently selecting the default", async () => {
    catalog();
    setup({ model_key: "removed" });
    await screen.findByText(/saved model is no longer a configured option/);
    expect((screen.getByLabelText("Generation model") as HTMLSelectElement).value).toBe(
      "__unavailable__",
    );
  });

  it("disables selection after a catalog error and permits an explicit retry", async () => {
    const request = vi.spyOn(api, "canvasModels").mockRejectedValue(new Error("offline"));
    setup();
    await screen.findByText(/Model options could not be loaded/);
    expect((screen.getByLabelText("Generation model") as HTMLSelectElement).disabled).toBe(true);
    fireEvent.click(screen.getByRole("button", { name: "Retry" }));
    await waitFor(() => expect(request).toHaveBeenCalledTimes(2));
    expect(screen.queryByRole("textbox", { name: "Generation model" })).toBeNull();
  });
});
