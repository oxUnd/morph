"""Production CLI and local, credential-free model peers."""
from contextlib import ExitStack
from http.server import BaseHTTPRequestHandler
import json
import os
from pathlib import Path
import subprocess
import tempfile
import threading

from loopback_http import LoopbackHTTPServer


VIDEO_OUTPUT = b"\0\0\0\020ftypisom\0\0\0\0\0\0\0\x09moovX\0\0\0\x09mdatX"


class ModelPeer(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def reply(self, data, status=200, kind="application/json"):
        body = data if isinstance(data, bytes) else json.dumps(data).encode()
        self.send_response(status)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        self.server.paths.append(self.path)
        if self.path.endswith("/tasks/fixture"):
            self.reply({"id": "fixture", "status": "succeeded",
                        "content": {"video_url": self.server.url + "/result.mp4"}})
        elif self.path == "/result.mp4":
            self.reply(VIDEO_OUTPUT, kind="video/mp4")
        else:
            self.reply({}, 404)

    def do_POST(self):
        self.server.paths.append(self.path)
        payload = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        if self.path.endswith("/images/generations"):
            self.reply({"error": {"code": "InputImageSensitiveContentDetected.PrivacyInformation",
                                  "param": "content[2]", "message": "fixture"}}, 400)
            return
        if self.path.endswith("/generations/tasks"):
            self.reply({"id": "fixture", "status": "queued"})
            return

        last = next((m for m in reversed(payload["messages"])
                     if m["role"] in ("user", "tool")), payload["messages"][-1])
        content = last["content"] if last["role"] == "user" else ""
        if isinstance(content, list):
            content = "".join(part.get("text", "") for part in content)
        self.server.calls.append((payload["model"], self.headers.get("Authorization"), content))
        tool = None
        if content == "REJECT_MEDIA":
            tool, args = "img_gen", {"prompt": "studio still life"}
        elif content == "SUBMIT_VIDEO":
            tool, args = "vid_gen", {"prompt": "clouds"}
        elif "Call only " in content:
            tool, encoded = content.split("Call only ")[1].split(" with ")
            args = json.JSONDecoder().raw_decode(encoded)[0]

        delta = {"content": "LOCAL_SUCCESS"}
        if last["role"] == "tool":
            if "privacy" in str(last["content"]):
                delta = {"content": "Image blocked by privacy review."}
            elif "fixture" in str(last["content"]):
                delta = {"content": "Video fixture is pending. Use query_only."}
        if tool:
            delta = {"tool_calls": [{"index": 0, "id": "fixture_call", "type": "function",
                                     "function": {"name": tool, "arguments": json.dumps(args)}}]}
        data = {"choices": [{"index": 0, "delta": delta, "finish_reason": None}]}
        events = ('data: ' + json.dumps(data) + '\n\n'
                  'data: {"choices":[{"index":0,"delta":{},"finish_reason":"stop"}]}\n\n'
                  'data: [DONE]\n\n')
        self.reply(events.encode(), kind="text/event-stream")


def check_runtime_options(binary):
    with ExitStack() as stack:
        tmp = stack.enter_context(tempfile.TemporaryDirectory(prefix="morph-cli-runtime-"))
        root = Path(tmp).resolve()

        def peer():
            server = stack.enter_context(LoopbackHTTPServer(("127.0.0.1", 0), ModelPeer))
            server.url = f"http://127.0.0.1:{server.server_port}"
            server.calls = []
            server.paths = []
            thread = threading.Thread(target=server.serve_forever, daemon=True)
            thread.start()
            stack.callback(thread.join)
            stack.callback(server.shutdown)
            return server

        base, alternate, media = peer(), peer(), peer()
        launch = root / "launch"
        launch.mkdir()
        config = root / "morph.toml"
        config.write_text(f"""[general]
output_dir='{root}/out'
[features]
hooks=false
[memory]
enabled=false
[model.text]
provider='openai'
model='local-only'
api_base='{base.url}/v1'
api_key_env='MORPH_LOCAL_CHECK'
retry_count=0
models=['alt']
[model.text.alt]
provider='deepseek'
adapter='deepseek'
api_base='{alternate.url}/v1'
model='alias-model'
api_key_env='MORPH_ALIAS_CHECK'
context_limit=64000
[model.image]
provider='openai'
adapter='volcengine-images'
api_base='{media.url}/v1'
api_key_env='MORPH_LOCAL_CHECK'
model='doubao-seedream-5-0-flash-260915'
[model.video]
provider='volcengine'
api_base='{media.url}/api/v3'
api_key_env='MORPH_LOCAL_CHECK'
model='doubao-seedance-2-0-260128'
poll_interval_seconds=2
poll_timeout_seconds=1
[permissions]
access='full'
approval='never'
reviewer='user'
""")
        env = dict(HOME=tmp, PATH=os.environ["PATH"], NO_PROXY="127.0.0.1",
                   MORPH_LOCAL_CHECK="local-only", MORPH_ALIAS_CHECK="alias-only")

        def run(*args, commands="", success=True):
            result = subprocess.run([binary, "-c", str(config), "-w", tmp, "--no-color", *args],
                                    input=commands, env=env, cwd=launch, text=True,
                                    timeout=25, capture_output=True)
            assert (result.returncode == 0) == success, (result.stdout[-2000:], result.stderr)
            return result.stdout + result.stderr

        run(commands=("/new first\n/model text alt\n/model raw exact-id\nbefore\n"
                      "/rename changed\nafter\n/new other\n/switch changed\nagain\n"
                      "/model text --default\nreset\n/quit\n"))
        assert alternate.calls == [("exact-id", "Bearer alias-only", text)
                                   for text in ("before", "after", "again")], alternate.calls
        assert base.calls == [("local-only", "Bearer local-only", "reset")], base.calls

        (root / "a b.wav").write_bytes(b"RIFF\x00\x00")
        (root / "clip.mp4").write_bytes(b"\x00\x01")
        run(commands=('/new media\n/attach "a b.wav"\n/attach clip.mp4\nsend\n'
                      '/attach clip.mp4\n/attach --clear\nclear\n/quit\n'))
        assert base.calls[-2][2] == (f"[AUDIO#1] [Audio: {root}/a b.wav]\n"
                                     f"[VIDEO#1] [Video: {root}/clip.mp4]\nsend")
        assert base.calls[-1][2] == "clear"
        output = run("--events", "json", "-p", '/render "a b.wav"')
        assert "audio: a b.wav" in output and "RIFF" not in output, output

        output = run("-s", "image", "--events", "json", "-p", "REJECT_MEDIA")
        events = [json.loads(line) for line in output.splitlines()]
        failure, = [event for event in events if event["name"] == "tool.failed"]
        guidance, = [event for event in events if event["name"] == "tool.recovery"]
        assert guidance["turn_id"] == failure["turn_id"]
        detail = guidance["data"]
        assert detail["phase"] == "submit", detail
        assert (detail["retry"], detail["reason"], detail["stage"], detail["input_index"]) == (
            "never", "media_privacy", "input", 2), detail
        assert "Image blocked by privacy review" in output, output
        assert media.paths == ["/v1/images/generations"], media.paths

        output = run("-s", "video", "-p", "SUBMIT_VIDEO")
        assert "fixture" in output and "query_only" in output, output
        patch = root / "models.toml"
        original = config.read_bytes()
        for invalid in ("[general]\nlog_level='debug'\n", "[model.video]\npoll_timeout_seconds=-1\n"):
            patch.write_text(invalid)
            run("setup", "--model-patch", str(patch), success=False)
            assert config.read_bytes() == original
        patch.write_text("""[model.video]
poll_interval_seconds=1
poll_timeout_seconds=10
models=['short']
[model.video.short]
model='fixture-video'
[model.video.short.capabilities]
max_reference_images=4
max_reference_videos=1
max_total_references=5
""")
        run("setup", "--model-patch", str(patch))
        assert any(p.read_bytes() == original for p in root.glob("morph.toml.*") if p.is_file())
        settings = run("-p", "/config")
        assert "connect_timeout_seconds" in settings and "poll_idle_timeout_seconds" in settings
        catalog = run("-p", "/model list video")
        assert "video/short: fixture-video" in catalog, catalog
        assert "Reference limits: images 4, videos 1" in catalog, catalog
        previous = len(base.calls)
        for bad in ("/video-jobs resume ../task", "/video-jobs list unknown-alias"):
            run("-s", "video", "-p", bad, success=False)
        assert len(base.calls) == previous
        output = run("-s", "video", "-p", "/video-jobs list --default")
        assert "fixture (5s)" in output, output
        output = run("-s", "video", "-p", "/video-jobs resume fixture")
        assert "video generated" in output, output
        output = run("-s", "video", "-p", "/video-jobs list")
        assert "No pending video tasks" in output, (output, base.calls[-4:])
        assert media.paths[1:] == ["/api/v3/contents/generations/tasks",
                                  "/api/v3/contents/generations/tasks/fixture", "/result.mp4"]
        assert any(p.read_bytes() == VIDEO_OUTPUT for p in (root / "out").rglob("*.mp4"))
