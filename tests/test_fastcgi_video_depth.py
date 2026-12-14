"""Opt-in integration test for an installed vid-depth package and local FastCGI build."""

import json
import os
import subprocess
import tempfile
import threading
import time
from pathlib import Path

from test_fastcgi_api import LoopbackHTTPServer, call, harness, wait_for_install


def exercise(root):
    (root / "exts").mkdir()
    (root / "exts" / "vid-depth").symlink_to(
        Path.home() / ".morph/exts/vid-depth", target_is_directory=True
    )
    model = LoopbackHTTPServer(("127.0.0.1", 0), harness.Model)
    model.daemon_threads = True
    threading.Thread(target=model.serve_forever, daemon=True).start()
    endpoint = root / "server.sock"
    config = root / "config.toml"
    config.write_text(f'''[general]
 output_dir="{root}/output"
 [ext]
 dir="{root}/exts"
 [memory]
 enabled=false
 [permissions]
 access="full"
 approval="never"
 reviewer="user"
 [features]
 hooks=false
 [model.text]
 provider="openai"
 model="api-test"
 api_base="http://127.0.0.1:{model.server_port}/v1"
 api_key_env="MORPH_API_TEST_KEY"
 retry_count=0
 ''')
    env = dict(
        os.environ,
        MORPH_FCGI_CONFIG=str(config),
        MORPH_FCGI_RUNTIME_DIR=str(root / "runtime"),
        MORPH_FCGI_DB=str(root / "test.db"),
        MORPH_FCGI_LISTEN="unix:" + str(endpoint),
        MORPH_FCGI_WORKERS="4",
        MORPH_FCGI_TRUST_HDR="X-Remote-User",
        MORPH_FCGI_ALLOW_SIGNUP="1",
        MORPH_FCGI_LOG_FILE=str(root / "server.log"),
        MORPH_FCGI_OUTPUT_DIR=str(root / "output"),
        MORPH_API_TEST_KEY="local-test",
        HOME=str(root),
    )
    with open(root / "stderr.log", "w") as log:
        process = subprocess.Popen(
            ["build/bin/morph-fastcgi"], env=env, stdout=log, stderr=log
        )
    try:
        user = wait_for_install(endpoint, process, root / "stderr.log")["user_id"]

        def api(method, path, data=None, extra=None):
            status, _, body = call(endpoint, method, path, data, user=user, extra=extra)
            assert status < 300, (status, body[:450])
            return json.loads(body)

        session = api("POST", "/api/sessions", {})["id"]
        route = "/api/canvas/" + session
        assert api("GET", route + "/models")["video_depth_available"]
        workspace = root / "runtime" / user / "workspace"
        workspace.mkdir(exist_ok=True, parents=True)
        source = workspace / "source.mp4"
        subprocess.run(
            [
                "ffmpeg",
                "-loglevel",
                "error",
                "-f",
                "lavfi",
                "-i",
                "testsrc2=size=640x360:rate=24:duration=2",
                "-c:v",
                "libx264",
                str(source),
            ],
            check=True,
        )
        file = {
            "root": "workspace",
            "path": source.name,
            "name": source.name,
            "type": "file",
            "mime": "video/mp4",
            "size_bytes": source.stat().st_size,
            "modified_at": int(source.stat().st_mtime),
        }
        board = {
            "format": "morph.canvas",
            "version": 1,
            "items": [
                {
                    "id": "v",
                    "kind": "file",
                    "file": file,
                    "x": 0,
                    "y": 0,
                    "width": 300,
                    "height": 260,
                },
                {
                    "id": "d",
                    "kind": "generation",
                    "modality": "video",
                    "prompt": "Extract depth",
                    "x": 400,
                    "y": 0,
                    "width": 360,
                    "height": 440,
                    "status": "idle",
                    "settings": {
                        "operation": "depth",
                        "size": "480p",
                        "duration": 1,
                        "start_time": 0.25,
                    },
                },
            ],
            "edges": [{"id": "e", "source": "v", "target": "d", "type": "video"}],
        }
        rev = api("PUT", route, board, {"HTTP_IF_MATCH": "0"})["revision"]
        req = {"request_id": "depth", "revision": rev, "node_ids": ["d"]}
        run = api("POST", route + "/runs", req)
        print("run", run["id"])
        base = {"run_id": run["id"], "node_id": "d"}

        def send(tool, args):
            release.delta = {
                "tool_calls": [
                    {
                        "index": 0,
                        "id": "c" + str(i),
                        "type": "function",
                        "function": {"name": tool, "arguments": json.dumps(args)},
                    }
                ]
            }
            release.set()

        stage = 0
        for i in range(25):
            body, release = harness.Model.requests.get(timeout=70)
            worker = any(
                m["role"] == "user" and "Depth worker" in m["content"]
                for m in body["messages"]
            )
            prev = next(
                (
                    m["content"]
                    for m in reversed(body["messages"])
                    if m["role"] == "tool"
                ),
                "",
            )
            if worker:
                if stage == 0:
                    assert "vid_depth" in [t["function"]["name"] for t in body["tools"]]
                    send("canvas_run", base)
                elif stage == 1:
                    assert "vid_depth" in prev
                    send(
                        "vid_depth",
                        {
                            "video": str(source.resolve()),
                            "resolution": "480p",
                            "start_time": 0.25,
                            "duration": 1,
                        },
                    )
                elif stage == 2:
                    assert json.loads(prev)["ok"]
                    send("canvas_inspect", {"view": "assets"})
                elif stage == 3:
                    asset = json.loads(prev)["data"]["items"][0]["id"]
                    send("canvas_result", dict(**base, asset_id=asset))
                else:
                    assert json.loads(prev)["ok"], prev[:500]
                    release.delta = {"content": "Recorded."}
                    release.set()
                stage += 1
            elif i == 0:
                send(
                    "spawn_agent",
                    {
                        "task_name": "depth",
                        "message": "Depth worker",
                        "fork_turns": "none",
                    },
                )
            elif stage < 5:
                send("wait_agent", {"timeout_ms": 10000})
            else:
                release.delta = {"content": "Done."}
                release.set()
                break
        for _ in range(100):
            result = api("GET", route + "/runs/" + run["id"])["value"]
            if result["status"] == "completed":
                break
            time.sleep(0.1)
        assert result["status"] == "completed", result
        print(result["status"], result["steps"][0]["status"])
        assert result["steps"][0]["status"] == "completed"
        print("DEPTH E2E PASS")
    finally:
        process.terminate()
        try:
            process.wait(3)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()
        model.shutdown()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="morph-depth-") as directory:
        exercise(Path(directory))
