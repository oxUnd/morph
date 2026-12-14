# vid_depth

A Morph executable extension for local relative depth estimation. It converts a
video to a silent, grayscale H.264 MP4 for use in `vid_gen.reference_videos`.
Depth retains shape, occlusion and framing. It can retain silhouettes, so do
not assume an output is anonymous. Extraction is offline. Sending the result
to a cloud video provider is a separate operation.

## Install

Use the matching Morph host from this checkout. Setup requires `uv`, `curl`
and Python 3.12. Select an interpreter under a system runtime path such as
`/usr` or `/opt` so it can be read by the extension sandbox. On Apple Silicon
with Homebrew, one example is
`export PYTHON=/opt/homebrew/opt/python@3.12/bin/python3.12`.

For a new installation, run from the repository root. Use your own configured
`[ext].dir` if different. Keep this directory private to your OS account.

```sh
(
  set -eu
  destination="$HOME/.morph/exts/vid-depth"
  mkdir -p "$HOME/.morph/exts"
  mkdir "$destination"
  cp exts/vid-depth/*.py exts/vid-depth/*.sh exts/vid-depth/manifest.toml \
     exts/vid-depth/requirements.txt "$destination/"
  cd "$destination"
  sh setup.sh
  .venv/bin/python -B test_depth.py
)
```

The setup script creates a dedicated virtual environment and downloads the
pinned inference code and Small weights. Both downloads are SHA-256 checked.
The [Video Depth Anything project](https://github.com/DepthAnything/Video-Depth-Anything/tree/4f5ae23172ba60fd7bc11ef671cca678842c7072)
and [Small checkpoint](https://huggingface.co/depth-anything/Video-Depth-Anything-Small)
are Apache-2.0 licensed. See `models/LICENSE` after setup. The installer
redirects the inference code's OpenCV resize imports to `depth_resize.py`
to avoid loading duplicate FFmpeg frameworks alongside PyAV.

Restart Morph and check `/ext info vid_depth` in the CLI. The executable opts
into `gpu` and `exec`. Its input and output access is scoped to the authorized
video file and a fresh per-call directory. It does not request network access,
environment inheritance, or the shared temporary-directory capability. Install
only reviewed packages.

## Extract

Ask Chat to extract depth from a local video. Example tool arguments

```json
{"video":"clip.mp4","resolution":"720p","start_time":0.5,"duration":5}
```

Both time parameters are optional and use seconds. Without a duration, the
extension decodes through the end of the source. It uses the first video stream.
Use a playable file with reliable frame timestamps. It preserves frame timing
relative to the first included frame and removes audio. Portrait and landscape
are supported up to a 5:1 aspect ratio. The output fits a 16:9 or 9:16 box
within the selected resolution and keeps the aspect ratio to even pixels.

| Resolution | Maximum output box (landscape) | Internal short edge for 16:9 |
| --- | --- | --- |
| 480p | 854 × 480 | 266 |
| 720p (default) | 1280 × 720 | 364 |

The model processes bounded chunks with eight shared frames at boundaries.
It aligns neighboring estimates and normalizes the clip once to avoid
per-frame contrast changes. The temporary half-precision depth buffer takes
about 108 MiB for ten seconds of 16:9 video at 24 fps at the 720p setting.
Choose shorter intervals for long videos to fit the host's tool deadline
and 300-second executable exchange timeout. CPU inference can be slower.

On Canvas, open **Depth** on one video, or drag its output port to blank
space and choose **Extract video depth**. Choose a resolution and optional
time range, then **Extract depth**. Chat runs the extraction. Connect the
resulting video to a generation step together with the desired image references.

## Device and queue

```toml
[ext.plugins.vid_depth.config]
device = "auto"

[concurrency.groups.gpu]
scope = "host"
max_concurrency = 1
max_queue_size = 32
queue_timeout_seconds = 300
```

Automatic selection checks CUDA, then MPS, then CPU. Force `cpu`, `mps` or
`cuda` to select a specific backend. CUDA requires a matching PyTorch build
and installed NVIDIA drivers. A forced unavailable backend reports an error.
The manifest caps this tool at one active call and assigns it to `gpu` even
when CPU is selected. The host scope coordinates Morph processes using the
same account and home directory. Calls waiting for admission do not load the
model. See [tool concurrency](../../docs/tool-concurrency.md).

The package tests use synthetic media and stubbed inference. To exercise
the real model, submit a one-second clip in Chat and inspect the attached MP4
and the reported `device` field. The service and CLI must resolve the same
extension installation to use identical settings.

### Three-process smoke test

With no other inference jobs active, use a varied 16:9 local MP4 at least
one second long. From the repository root run

```sh
package="$HOME/.morph/exts/vid-depth"
"$package/.venv/bin/python" -B "$package/smoke_cli.py" build/bin/morph /path/to/clip.mp4
```

This starts a loopback model fixture, three real CLI processes in a shared
temporary home, and three one-second 480p extractions. It checks the queue
events, output duration, grayscale values and H.264 encoding. The fixture
never sends media or prompts to an external provider. Its isolated home
means the test does not coordinate with GPU jobs in your ordinary account.

One run on an Apple M1 Pro with 32 GiB of unified memory and MPS available
produced three valid 24-frame 480p clips. Reported admission waits were 4 ms,
14,998 ms and 30,014 ms. With a single GPU slot, successive calls started
about 15 seconds apart. Each call launched its own Python process and loaded
the model. Longer clips reuse the model within that call, so timings do not
scale directly with clip length. A separate MPS run produced a 1280 × 720
clip at 24 fps. These measurements describe one machine. Start with one
slot and a short 480p interval when testing another device.
