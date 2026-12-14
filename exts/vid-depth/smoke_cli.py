"""Opt-in three-process smoke test. Requires a built CLI and installed model."""

from concurrent.futures import ThreadPoolExecutor
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import threading
import time

import av
import numpy as np


class Fixture(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_POST(self):
        body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        completed = any(m["role"] == "tool" for m in body.get("messages", []))
        delta = {"content": "Depth ready"}
        if body.get("tools") and not completed:
            self.server.ready.wait(timeout=45)
            params = {"video": str(self.server.clip), "resolution": "480p", "duration": 1}
            function = {"name": "vid_depth", "arguments": json.dumps(params)}
            delta = {"tool_calls": [{"index": 0, "type": "function",
                                     "id": "depth", "function": function}]}
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.end_headers()
        for data, reason in [(delta, None), ({}, "stop")]:
            chunk = {"choices": [{"index": 0, "delta": data, "finish_reason": reason}]}
            self.wfile.write(("data: " + json.dumps(chunk) + "\n\n").encode())
        self.wfile.write(b"data: [DONE]\n\n")


def check_video(path):
    with av.open(str(path)) as video:
        assert len(video.streams.video) == 1 and not video.streams.audio
        stream = video.streams.video[0]
        assert stream.codec_context.name == "h264"
        frames = list(video.decode(stream))
        assert frames and abs(float(stream.duration * stream.time_base) - 1) < 0.1
        frame = frames[len(frames) // 2]
        assert (frame.width, frame.height) == (854, 480)
        rgb = frame.to_ndarray(format="rgb24")
        assert np.ptp(rgb, axis=2).max() <= 2 and np.ptp(rgb) > 32
        return len(frames)


def invoke(cli, server, index):
    root = server.clip.parent
    config = root / f"config-{index}.toml"
    output = root / f"output-{index}"
    config.write_text(f"""[general]
output_dir = {json.dumps(str(output))}
[features]
hooks = false
[memory]
enabled = false
learn_from_chats_enabled = false
save_tasks_enabled = false
[model.text]
provider = "openai"
model = "depth-test"
api_base = "http://127.0.0.1:{server.server_port}/v1"
api_key_env = "MORPH_MOCK_KEY"
retry_count = 0
[ext]
dir = {json.dumps(str(root / "exts"))}
[concurrency.groups.gpu]
max_concurrency = 1
scope = "host"
""")
    env = dict(os.environ, HOME=str(root / "home"), MORPH_MOCK_KEY="local-test",
               NO_PROXY="127.0.0.1", no_proxy="127.0.0.1")
    run = subprocess.run([cli, "-c", config, "-w", root, "-s", f"depth-{index}",
                          "--events", "json", "-p", "Use vid_depth on clip.mp4"],
                         cwd=root, env=env, capture_output=True, text=True, timeout=630)
    assert run.returncode == 0, run.stderr
    events = [json.loads(line) for line in run.stdout.splitlines() if line.startswith("{")]
    calls = [e for e in events if e.get("type") == "tool" and e["data"].get("tool") == "vid_depth"]
    names = [e["name"] for e in calls]
    assert names[-3:] == ["tool.admitted", "tool.running", "tool.result"], calls
    path, = list(output.rglob("*.mp4"))
    frames = check_video(path)
    wait = calls[-3]["data"]["wait_ms"]
    print(f"Process {index}: {frames} grayscale frames, waited {wait} ms")
    return "tool.queued" in names


def main(cli, video):
    with tempfile.TemporaryDirectory(prefix="morph-depth-") as tmp, \
            ThreadingHTTPServer(("127.0.0.1", 0), Fixture) as server:
        root = Path(tmp).resolve()
        (root / "home").mkdir()
        (root / "exts").mkdir()
        (root / "exts" / "vid-depth").symlink_to(Path(__file__).resolve().parent)
        server.clip = root / "clip.mp4"
        shutil.copyfile(video, server.clip)
        server.ready = threading.Barrier(3)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        try:
            with ThreadPoolExecutor(max_workers=3) as pool:
                first = pool.submit(invoke, cli, server, 0)
                # Let the first CLI initialize its home before two peers join.
                limit = time.monotonic() + 30
                while not server.ready.n_waiting and time.monotonic() < limit and not first.done():
                    time.sleep(0.05)
                jobs = [first] + [pool.submit(invoke, cli, server, i) for i in (1, 2)]
                assert sum(job.result() for job in jobs) == 2, "Expected two queued calls"
        finally:
            server.shutdown()


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve())
