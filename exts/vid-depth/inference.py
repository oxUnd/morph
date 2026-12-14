"""Bounded-window relative depth processing with one scale per clip."""

from fractions import Fraction
from itertools import islice
import math
from pathlib import Path
import tempfile
import uuid

import av
from PIL import Image
import numpy as np
import torch

from video_depth_anything.video_depth import VideoDepthAnything


def load(device):
    if device == "auto":
        device = ("cuda" if torch.cuda.is_available() else
                  "mps" if torch.backends.mps.is_available() else "cpu")
    model = VideoDepthAnything(encoder="vits", features=64, out_channels=[48, 96, 192, 384])
    weights = Path(__file__).resolve().parent / "models" / "small.pth"
    model.load_state_dict(torch.load(weights, map_location="cpu", weights_only=True))
    return model.to(device).eval(), device


def dimensions(w, h, target):
    if min(w, h) < 1 or max(w, h) > min(w, h) * 5:
        raise ValueError("Unsupported video aspect ratio")
    ratio = min(target / min(w, h), target * 16 / 9 / max(w, h))
    return round(w * ratio / 2) * 2, round(h * ratio / 2) * 2


def frames(source, stream, start, end, rate, size):
    origin = stream.start_time or 0
    if start:
        source.seek(origin + int(start / stream.time_base), stream=stream)
    for i, frame in enumerate(source.decode(stream)):
        time = (frame.pts - origin) * stream.time_base if frame.pts is not None else i / rate
        if time < start:
            continue
        if end is not None and time >= end:
            break
        rgb = np.rot90(frame.to_ndarray(format="rgb24"), frame.rotation // 90)
        dims = dimensions(rgb.shape[1], rgb.shape[0], size)
        resized = Image.fromarray(rgb).resize(dims, Image.Resampling.BILINEAR)
        yield time, rgb.shape[:2], np.asarray(resized)


def aligned_windows(model, device, images, size, rate):
    # VDA uses 32-frame windows internally. Bound its total per-call storage,
    # fitting and blending over the eight common frames at each boundary.
    overlap = 8
    retained = []
    previous = None
    while True:
        chunk = retained + list(islice(images, 88 - len(retained)))
        if len(chunk) == len(retained):
            if previous is not None:
                yield from zip(retained, previous)
            return
        inputs = np.stack([image for _, image in chunk])
        depths, _ = model.infer_video_depth(inputs, float(rate), input_size=size,
                                            device=device, fp32=device != "cuda")
        if not np.isfinite(depths).all():
            raise RuntimeError("Invalid depth estimates")
        if previous is not None:
            a = depths[:overlap, ::4, ::4].astype(np.float64)
            b = previous[:, ::4, ::4].astype(np.float64)
            covariance = np.mean((a - a.mean()) * (b - b.mean()))
            scale = np.clip(covariance / max(a.var(), 1e-10), 0.1, 10) if covariance > 0 else 1
            depths *= scale
            depths += b.mean() - scale * a.mean()
            blend = np.linspace(0, 1, overlap, dtype=np.float32)[:, None, None]
            depths[:overlap] = previous * (1 - blend) + depths[:overlap] * blend
        if len(chunk) < 88:
            yield from zip(chunk, depths)
            return
        yield from zip(chunk[:-overlap], depths[:-overlap])
        retained, previous = chunk[-overlap:], depths[-overlap:].copy()


def encode(path, samples, times, shape, dimensions_out, low, high, rate):
    with av.open(str(path), "w", format="mp4", options={"movflags": "+faststart"}) as dest:
        stream = dest.add_stream("libx264", rate=rate)
        stream.codec_context.width, stream.codec_context.height = dimensions_out
        stream.codec_context.pix_fmt = "yuv420p"
        stream.codec_context.options = {"crf": "16", "preset": "veryfast"}
        stream.codec_context.time_base = Fraction(1, 90000)
        samples.seek(0)
        for time in times:
            sample = np.fromfile(samples, np.float16, math.prod(shape)).reshape(shape)
            values = (sample.astype(np.float32) - low) * (255 / max(high - low, 1e-6))
            gray = Image.fromarray(values.clip(0, 255).astype(np.uint8)).resize(dimensions_out)
            frame = av.VideoFrame.from_ndarray(np.asarray(gray), format="gray")
            frame.time_base = stream.codec_context.time_base
            frame.pts = round((time - times[0]) / frame.time_base)
            dest.mux(stream.encode(frame))
        dest.mux(stream.encode())


def extract(src, output, start, duration, resolution, device):
    size, target = (266, 480) if resolution == "480p" else (364, 720)
    end = start + duration if duration else None
    final = output / f"depth-{uuid.uuid4().hex}.mp4"
    times = []
    low, high = math.inf, -math.inf
    with av.open(str(src), options={"protocol_whitelist": "file"}) as source, \
            tempfile.TemporaryFile(dir=output) as samples:
        if not source.streams.video:
            raise ValueError("Input contains no video stream")
        stream = source.streams.video[0]
        rate = stream.average_rate or stream.guessed_rate or Fraction(24)
        iterator = frames(source, stream, start, end, rate, size)
        first = next(iterator, None)
        if first is None:
            raise ValueError("No frames in the requested time range")
        height, width = first[1]
        dims = dimensions(width, height, target)
        shape = first[2].shape[:2]

        def images():
            yield first[0], first[2]
            for stamp, _, image in iterator:
                if image.shape[:2] != shape:
                    raise ValueError("Video dimensions changed within the selected range")
                yield stamp, image

        model, device = load(device)
        for (time, _), depth in aligned_windows(model, device, images(), size, rate):
            times.append(time)
            low, high = min(low, float(depth.min())), max(high, float(depth.max()))
            depth.astype(np.float16).tofile(samples)
        with tempfile.NamedTemporaryFile(dir=output, suffix=".mp4", delete=False) as file:
            partial = Path(file.name)
        try:
            encode(partial, samples, times, shape, dims, low, high, rate)
            partial.replace(final)
        finally:
            partial.unlink(missing_ok=True)
    return {"kind": "video", "path": str(final), "mime": "video/mp4",
            "width": dims[0], "height": dims[1], "size_bytes": final.stat().st_size,
            "duration_seconds": float(times[-1] - times[0] + 1 / rate),
            "fps": float(rate), "device": device}
