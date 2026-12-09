#!/usr/bin/env python3
"""Opt-in file-manager benchmark; never registered with ctest or npm test.

Uses an existing Linux source checkout, an isolated FastCGI store and hard-linked
fixtures. It never builds or executes the downloaded source. --serve exposes the
real API on loopback for web/bench/file-manager.html through the Vite proxy.
"""
import argparse
import base64
import http.server
import json
import os
from pathlib import Path
import shutil
import sqlite3
import statistics
import subprocess
import sys
import tempfile
import time
import urllib.parse

REPOSITORY = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPOSITORY / "tests"))
import test_fastcgi_api as api_harness


def link_file(source, destination):
    try:
        os.link(source, destination)
    except OSError:
        shutil.copyfile(source, destination)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--binary", type=Path, default=REPOSITORY / "build/bin/morph-fastcgi")
    parser.add_argument("--files", type=int, default=8000)
    parser.add_argument("--serve", action="store_true")
    parser.add_argument("--port", type=int, default=8765)
    parser.add_argument("--results", type=Path,
                        default=REPOSITORY / "build/file-manager-benchmark/results.json")
    args = parser.parse_args()
    source = args.source.resolve()
    if not (source / "COPYING").is_file() or not (source / "include/linux").is_dir():
        parser.error("--source must be an extracted Linux source tree")
    if not 200 <= args.files <= 10000:
        parser.error("--files must be between 200 and the directory limit of 10000")
    source_files = sorted(path for path in source.rglob("*")
                          if path.is_file() and not path.is_symlink())
    images = [path for path in source_files if path.suffix.lower() == ".png"]
    if not images:
        images = [REPOSITORY / "misc/morph-logo.png"]
    args.results.parent.mkdir(parents=True, exist_ok=True)
    report = {"source": str(source), "source_files": len(source_files), "media_fixture": str(images[0]), "browser_runs": []}
    with tempfile.TemporaryDirectory(prefix="morph-file-bench-") as temporary:
        root = Path(temporary)
        endpoint = root / "server.sock"
        database = root / "web.db"
        config = root / "config.toml"
        config.write_text('''[memory]
enabled = false
[features]
hooks = false
[model.text]
provider = "openai"
model = "file-benchmark"
api_base = "http://127.0.0.1:9/v1"
api_key_env = "MORPH_FILE_BENCH_KEY"
retry_count = 0
''')
        environment = dict(os.environ, MORPH_FCGI_CONFIG=str(config),
                           MORPH_FCGI_DB=str(database), MORPH_FCGI_RUNTIME_DIR=str(root / "runtime"),
                           MORPH_FCGI_OUTPUT_DIR=str(root / "output"),
                           MORPH_FCGI_LISTEN="unix:" + str(endpoint),
                           MORPH_FCGI_WORKERS="4", MORPH_FCGI_TRUST_HDR="X-Remote-User",
                           MORPH_FCGI_LOG_FILE=str(root / "server.log"),
                           MORPH_FILE_BENCH_KEY="benchmark-only")
        with (root / "stderr.log").open("w") as log:
            process = subprocess.Popen([str(args.binary.resolve())], env=environment,
                                       stdout=log, stderr=log)
            server = None
            try:
                admin = api_harness.wait_for_install(endpoint, process, root / "stderr.log")
                user = admin["user_id"]
                status, _, body = api_harness.call(endpoint, "POST", "/api/sessions",
                                                  {"name": "Linux file benchmark"}, user=user)
                assert status == 201, body
                session = json.loads(body)["id"]
                status, _, body = api_harness.call(endpoint, "POST", "/api/login",
                    extra={"HTTP_AUTHORIZATION": "Basic " + base64.b64encode(
                        b"apitest:test-password-123").decode()})
                assert status == 200, body
                token = json.loads(body)["token"]
                workspace = root / "runtime" / user / "workspace"
                stress = workspace / "linux-files"
                stress.mkdir()
                fixtures = source_files[:args.files]
                for index, path in enumerate(fixtures):
                    link_file(path, stress / f"{index:05d}-{path.name[:180]}")
                output = root / "output" / user
                output.mkdir(parents=True, exist_ok=True)
                rows = []
                generation = json.dumps({"prompt_unavailable": True})
                video = root / "thumbnail.webm"
                encoder = shutil.which("ffmpeg")
                if encoder:
                    subprocess.run([encoder, "-v", "error", "-f", "lavfi", "-i",
                        "testsrc2=size=160x90:rate=12", "-t", "1", "-c:v", "libvpx-vp9",
                        str(video)], check=True, timeout=20)
                video_count = 20 if video.is_file() else 0
                media = [images[index % len(images)] for index in range(200 - video_count)]
                media.extend([video] * video_count)
                report.update(image_entries=200 - video_count, video_entries=video_count)
                for index, path in enumerate([*fixtures[:1000], *media]):
                    name = f"{index:05d}-{path.name[:100]}"
                    link_file(path, output / name)
                    mime = "image/png" if path.suffix.lower() == ".png" else (
                        "video/webm" if path.suffix.lower() == ".webm" else "text/plain")
                    rows.append((f"art_bench_{index:06d}", user, session,
                                 mime.split("/")[0] if mime != "text/plain" else "file", mime,
                                 name, f"{user}/{name}", path.stat().st_size, "ready", index, generation))
                # Raw data belongs only to this disposable benchmark fixture.
                with sqlite3.connect(database) as connection:
                    connection.executemany("INSERT INTO fcgi_artifacts "
                        "(id,user_id,session_id,kind,mime,filename,relative_path,size_bytes,status,created_at,generation_json) "
                        "VALUES (?,?,?,?,?,?,?,?,?,?,?)", rows)
                files_route = f"/api/sessions/{session}/files"
                latencies = []
                names = []
                for offset in range(0, len(fixtures), 200):
                    started = time.perf_counter()
                    status, _, body = api_harness.call(endpoint, "GET", files_route, user=user,
                        query=urllib.parse.urlencode({"root": "workspace", "path": "linux-files", "offset": offset}))
                    latencies.append((time.perf_counter() - started) * 1000)
                    assert status == 200, body
                    page = json.loads(body)
                    assert len(page["items"]) <= 200
                    names.extend(item["name"] for item in page["items"])
                assert len(names) == len(set(names)) == len(fixtures)
                assert names == sorted(names)
                report.update(directory_entries=len(fixtures), artifact_entries=len(rows),
                    directory_pages=len(latencies), directory_first_ms=round(latencies[0], 2),
                    directory_median_ms=round(statistics.median(latencies), 2),
                    directory_p95_ms=round(sorted(latencies)[int((len(latencies) - 1) * .95)], 2))
                artifact_ids = []
                artifact_times = []
                for offset in range(0, len(rows), 50):
                    started = time.perf_counter()
                    status, _, body = api_harness.call(endpoint, "GET", f"/api/sessions/{session}/artifacts",
                        user=user, query=f"limit=50&offset={offset}")
                    artifact_times.append((time.perf_counter() - started) * 1000)
                    assert status == 200, body
                    page = json.loads(body)
                    assert len(page["items"]) <= 50
                    artifact_ids.extend(item["id"] for item in page["items"])
                assert len(artifact_ids) == len(set(artifact_ids)) == len(rows)
                report.update(artifact_pages=len(artifact_times),
                    artifact_first_ms=round(artifact_times[0], 2),
                    artifact_p95_ms=round(sorted(artifact_times)[int((len(artifact_times) - 1) * .95)], 2))
                args.results.write_text(json.dumps(report, indent=2) + "\n")
                print(json.dumps(report), flush=True)
                if not args.serve:
                    return

                class Proxy(http.server.BaseHTTPRequestHandler):
                    def log_message(self, *_arguments):
                        pass

                    def do_GET(self):
                        parsed = urllib.parse.urlsplit(self.path)
                        if parsed.path == "/api/benchmark-config":
                            raw = json.dumps({"sessionId": session, **report}).encode()
                            self.send_response(200)
                            self.send_header("Content-Type", "application/json")
                            self.send_header("Content-Length", str(len(raw)))
                            self.end_headers()
                            self.wfile.write(raw)
                            return
                        native = parsed.path.endswith("/files/content")
                        extra = {"HTTP_COOKIE": self.headers.get("Cookie", "")} if native else {
                            "HTTP_AUTHORIZATION": "Bearer " + token}
                        if self.headers.get("Range"):
                            extra["HTTP_RANGE"] = self.headers["Range"]
                        status, headers, raw = api_harness.call(endpoint, "GET", parsed.path,
                            query=parsed.query, extra=extra, binary=True)
                        self.send_response(status)
                        for key, value in headers.items():
                            if key not in {"content-length", "connection", "status"}:
                                self.send_header(key, value)
                        self.send_header("Content-Length", str(len(raw)))
                        self.end_headers()
                        try:
                            self.wfile.write(raw)
                        except (BrokenPipeError, ConnectionResetError):
                            pass

                    def do_POST(self):
                        if self.path != "/api/benchmark-results":
                            self.send_error(405)
                            return
                        length = int(self.headers.get("Content-Length", "0"))
                        if not 0 < length < 65536:
                            self.send_error(413)
                            return
                        result = json.loads(self.rfile.read(length))
                        report["browser_runs"].append(result)
                        args.results.write_text(json.dumps(report, indent=2) + "\n")
                        print(json.dumps(result), flush=True)
                        self.send_response(204)
                        self.end_headers()

                server = http.server.ThreadingHTTPServer(("127.0.0.1", args.port), Proxy)
                print(f"API ready on 127.0.0.1:{args.port}; session {session}", flush=True)
                server.serve_forever()
            finally:
                if server:
                    server.server_close()
                process.terminate()
                try:
                    process.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
