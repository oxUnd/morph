"""One offline Morph video-transform call. Only JSON-RPC is written to stdout."""

from contextlib import redirect_stdout
import json
import math
import os
from pathlib import Path
import sys
import tempfile


def seconds(value, name, positive=False):
    if (type(value) not in (int, float) or not math.isfinite(value) or value < 0 or
            (positive and value == 0)):
        raise ValueError(f"Invalid {name} in seconds")
    return value


def run(request):
    params, context = request.get("params"), request.get("context")
    if request.get("jsonrpc") != "2.0" or request.get("method") != "run":
        raise ValueError("Expected a JSON-RPC run request")
    if not isinstance(params, dict) or not isinstance(context, dict):
        raise ValueError("Expected params and video transform context")
    if set(params) - {"video", "resolution", "start_time", "duration"}:
        raise ValueError("Unknown depth extraction parameter")
    src = Path(params.get("video", ""))
    output = Path(context.get("output_dir", ""))
    if not src.is_absolute() or not src.is_file():
        raise ValueError("Expected a local video file")
    if not output.is_absolute() or not output.is_dir():
        raise ValueError("Expected an authorized output directory")
    resolution = params.get("resolution", "720p")
    if resolution not in ("480p", "720p"):
        raise ValueError("Expected 480p or 720p")
    start = seconds(params.get("start_time", 0), "start_time")
    duration = seconds(params["duration"], "duration", True) if "duration" in params else None
    device = context.get("settings", {}).get("device", "auto")
    if device not in ("auto", "cpu", "mps", "cuda"):
        raise ValueError("Invalid vid_depth device setting")

    # Use the authorized output directory for temporary files instead of
    # granting the process access to unrelated system temporary directories.
    tempfile.tempdir = os.environ["TMPDIR"] = str(output)
    root = Path(__file__).resolve().parent
    sys.path[:0] = [str(root), str(root / "models")]
    from inference import extract
    return extract(src, output, start, duration, resolution, device)


def handle(stream):
    reply = {"jsonrpc": "2.0", "id": None}
    try:
        request = json.loads(stream.readline())
        if not isinstance(request, dict):
            raise ValueError("Expected a JSON-RPC object")
        reply["id"] = request["id"]
        with redirect_stdout(sys.stderr):
            reply["result"] = run(request)
    except (ValueError, TypeError, KeyError, OverflowError) as e:
        reply["error"] = {"code": -32602, "message": str(e)}
    except Exception as e:
        reply["error"] = {"code": -32000, "message": f"Depth extraction failed: {e}"}
    return reply


if __name__ == "__main__":
    print(json.dumps(handle(sys.stdin), allow_nan=False))
