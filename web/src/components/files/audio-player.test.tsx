import { act, fireEvent, render, screen, waitFor } from "@testing-library/react";
import { afterEach, expect, it, vi } from "vitest";
import { AudioPlayer, AudioPreview } from "./audio-player";

afterEach(() => vi.restoreAllMocks());

it("offers labeled native playback without autoplay or preloading chat audio", () => {
  const onInfo = vi.fn();
  const view = render(<AudioPlayer name="Soundtrack.mp3" url="/audio.mp3" onInfo={onInfo} />);
  const player = view.container.querySelector("audio") as HTMLAudioElement;
  expect(player.controls).toBe(false);
  expect(screen.getByRole("button", { name: "Play Soundtrack.mp3" })).toBeTruthy();
  expect(player.preload).toBe("none");
  expect(player.autoplay).toBe(false);
  expect(player.getAttribute("aria-label")).toBe("Soundtrack.mp3");
  Object.defineProperty(player, "duration", { configurable: true, value: 123.45 });
  fireEvent.loadedMetadata(player);
  expect(onInfo).toHaveBeenCalledWith({ duration_seconds: 123.45 });
  player.currentTime = 12;
  view.rerender(<AudioPlayer name="Soundtrack.mp3" url="/audio.mp3" onInfo={onInfo} />);
  expect(view.container.querySelector("audio")).toBe(player);
  expect(player.currentTime).toBe(12);
});

it("ignores unknown durations and retries a failed stream without replacing its controls", () => {
  const onInfo = vi.fn();
  const load = vi.spyOn(HTMLMediaElement.prototype, "load").mockImplementation(() => {});
  const view = render(<AudioPlayer name="audio.wav" url="/audio.wav" onInfo={onInfo} />);
  const player = view.container.querySelector("audio") as HTMLAudioElement;
  Object.defineProperty(player, "duration", { value: Number.POSITIVE_INFINITY });
  fireEvent.loadedMetadata(player);
  expect(onInfo).not.toHaveBeenCalled();
  fireEvent.error(player);
  expect(screen.getByRole("alert").textContent).toContain("compatible app");
  fireEvent.click(screen.getByRole("button", { name: "Retry audio" }));
  expect(load).toHaveBeenCalledOnce();
  expect(screen.queryByRole("alert")).toBeNull();
  expect(view.container.querySelector("audio")).toBe(player);
});

it("does not carry an old stream error into a new file URL", () => {
  const view = render(<AudioPlayer name="audio.wav" url="/old.wav" />);
  fireEvent.error(view.container.querySelector("audio") as HTMLAudioElement);
  expect(screen.getByRole("alert")).toBeTruthy();
  view.rerender(<AudioPlayer name="new.wav" url="/new.wav" />);
  expect(screen.queryByRole("alert")).toBeNull();
});

it("provides a contained file-manager audio view and reads metadata without autoplay", () => {
  const view = render(
    <AudioPreview name="A long recording.wav" mime="audio/wav" url="/audio.wav" />,
  );
  expect(screen.getByRole("region", { name: "Audio preview" })).toBeTruthy();
  expect(screen.getByText("A long recording.wav")).toBeTruthy();
  expect(view.container.querySelector("audio")?.preload).toBe("metadata");
  expect(view.container.querySelector("audio")?.autoplay).toBe(false);
});

it("plays, pauses and seeks real media using compact controls with known duration", async () => {
  const play = vi.spyOn(HTMLMediaElement.prototype, "play").mockResolvedValue();
  const pause = vi.spyOn(HTMLMediaElement.prototype, "pause").mockImplementation(() => {});
  const view = render(<AudioPlayer name="voice.wav" url="/voice.wav" duration={90} />);
  const audio = view.container.querySelector("audio") as HTMLAudioElement;
  expect(screen.getByText("1:30")).toBeTruthy();
  await act(async () => fireEvent.click(screen.getByRole("button", { name: "Play voice.wav" })));
  expect(play).toHaveBeenCalledOnce();
  Object.defineProperty(audio, "paused", { configurable: true, value: false });
  fireEvent.play(audio);
  fireEvent.click(screen.getByRole("button", { name: "Pause voice.wav" }));
  expect(pause).toHaveBeenCalledOnce();
  Object.defineProperty(audio, "readyState", { configurable: true, value: 1 });
  fireEvent.change(screen.getByRole("slider", { name: "Seek voice.wav" }), {
    target: { value: "30" },
  });
  expect(audio.currentTime).toBe(30);
  audio.currentTime = 32;
  fireEvent.timeUpdate(audio);
  expect(screen.getByText("0:32")).toBeTruthy();
  fireEvent.click(screen.getByRole("button", { name: "Playback speed 1x" }));
  expect(audio.playbackRate).toBe(1.25);
  fireEvent.click(screen.getByRole("button", { name: "Mute voice.wav" }));
  expect(audio.muted).toBe(true);
  await waitFor(() =>
    expect(screen.getByRole("button", { name: "Unmute voice.wav" })).toBeTruthy(),
  );
});

it("applies a seek requested before metadata arrives and handles rejected playback", async () => {
  const load = vi.spyOn(HTMLMediaElement.prototype, "load").mockImplementation(() => {});
  vi.spyOn(HTMLMediaElement.prototype, "play").mockRejectedValue(new Error("Unavailable"));
  const view = render(<AudioPlayer name="voice.wav" url="/voice.wav" duration={90} />);
  const audio = view.container.querySelector("audio") as HTMLAudioElement;
  fireEvent.change(screen.getByRole("slider", { name: "Seek voice.wav" }), {
    target: { value: "30" },
  });
  expect(load).toHaveBeenCalledOnce();
  Object.defineProperty(audio, "duration", { value: 90 });
  fireEvent.loadedMetadata(audio);
  expect(audio.currentTime).toBe(30);
  await act(async () => fireEvent.click(screen.getByRole("button", { name: "Play voice.wav" })));
  expect(screen.getByRole("alert").textContent).toContain("compatible app");
  expect(screen.queryByRole("status")).toBeNull();
});
