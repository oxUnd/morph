import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { fireEvent, render, screen, waitFor } from "@testing-library/react";
import { afterEach, expect, it, vi } from "vitest";
import { api } from "@/lib/api";
import type { ManagedFile } from "@/lib/files";
import VideoTiming from "./canvas-video-timing";

afterEach(() => {
  vi.restoreAllMocks();
  vi.unstubAllGlobals();
});

const file: ManagedFile = {
  root: "output",
  path: "take.mp4",
  name: "take.mp4",
  type: "file",
  mime: "video/mp4",
  size_bytes: 200000000,
  modified_at: 1,
  version: "selected",
};

async function setup(length?: number, duration = 8, start = 2, fps = 25) {
  vi.stubGlobal(
    "ResizeObserver",
    class {
      observe() {}
      unobserve() {}
      disconnect() {}
    },
  );
  vi.spyOn(HTMLCanvasElement.prototype, "getContext").mockReturnValue(null);
  const download = vi.spyOn(api, "fileContent");
  vi.spyOn(api, "fileMeta").mockResolvedValue({ ...file, stream_url: "/clip?path=take.mp4" });
  vi.spyOn(api, "fileMediaInfo").mockResolvedValue({ frame_rate: fps, duration_seconds: duration });
  const change = vi.fn();
  const block = vi.fn();
  const view = render(
    <QueryClientProvider client={new QueryClient()}>
      <VideoTiming
        sessionId="s"
        file={file}
        compact={false}
        start={start}
        length={length}
        disabled={false}
        onChange={change}
        onBlocked={block}
      />
    </QueryClientProvider>,
  );
  const video = view.container.querySelector("video");
  if (!video) throw new Error("Missing source preview");
  await waitFor(() => expect(video.src).toContain("/clip?path=take.mp4&version=selected"));
  Object.defineProperty(video, "duration", { value: duration });
  fireEvent.loadedMetadata(video);
  expect(download).not.toHaveBeenCalled();
  expect(change).not.toHaveBeenCalled();
  return { video, change, block };
}

it("uses the source rate for steps, keyboard navigation and the final usable frame", async () => {
  const { change, block } = await setup();
  expect(block).toHaveBeenLastCalledWith(false);
  fireEvent.click(await screen.findByRole("button", { name: "Next frame" }));
  expect(change).toHaveBeenLastCalledWith({ start_time: 2.04 });
  fireEvent.click(screen.getByRole("button", { name: "Previous frame" }));
  expect(change).toHaveBeenLastCalledWith({ start_time: 1.96 });
  fireEvent.keyDown(screen.getByRole("slider"), { key: "End" });
  expect(change).toHaveBeenLastCalledWith({ start_time: 7.96 });
});

it("keeps a clip's opposite boundary fixed when either handle moves", async () => {
  const { change } = await setup(4);
  screen.getByRole("slider", { name: "Clip start" }).focus();
  fireEvent.keyDown(screen.getByRole("slider", { name: "Clip start" }), { key: "ArrowRight" });
  expect(change).toHaveBeenLastCalledWith({ start_time: 2.04, duration: 3.96 });
  screen.getByRole("slider", { name: "Clip end" }).focus();
  fireEvent.keyDown(screen.getByRole("slider", { name: "Clip end" }), { key: "ArrowLeft" });
  expect(change).toHaveBeenLastCalledWith({ start_time: 2, duration: 3.96 });
});

it("leaves an off-grid start time unchanged at fractional frame rates", async () => {
  const { change } = await setup(4, 8.008, 1, 30000 / 1001);
  const end = screen.getByRole("slider", { name: "Clip end" });
  await waitFor(() => expect(end.getAttribute("aria-valuenow")).toBe("150"));
  end.focus();
  fireEvent.keyDown(end, { key: "ArrowLeft" });
  expect(change).toHaveBeenLastCalledWith({ start_time: 1, duration: 3.971633 });
});

it("blocks trims shorter than the processor's one-second minimum", async () => {
  const { block } = await setup(5, 0.8, 0);
  expect(block).toHaveBeenLastCalledWith(true);
  expect(screen.getByText(/at least one second/)).toBeTruthy();
});

it("allows manual timing if the decoder fails", async () => {
  const { video, change, block } = await setup();
  fireEvent.error(video);
  expect(block).toHaveBeenLastCalledWith(false);
  expect(screen.queryByRole("slider")).toBeNull();
  const field = screen.getByLabelText("Position (s)");
  fireEvent.change(field, { target: { value: "3.44" } });
  fireEvent.blur(field);
  expect(change).toHaveBeenLastCalledWith({ start_time: 3.44 });
});
