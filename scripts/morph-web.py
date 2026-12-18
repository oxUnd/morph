#!/usr/bin/env python3
"""Manage the Homebrew Web console as the current user."""

import argparse
import fcntl
import http.client
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import time

from morph_web_ports import HOST, RELAY_PORT, WEB_PORT, start_on_free_ports


PACKAGE = Path(__file__).resolve().parent
ROOT = Path.home() / ".morph/web"
RUN = ROOT / "run"
LOG = ROOT / "log"
STATE = RUN / "homebrew.json"
SOCKET = RUN / "fastcgi.sock"
COMPONENTS = ("nginx", "canvas", "fastcgi")
DEFAULTS = {"port": WEB_PORT, "relay": RELAY_PORT, "processes": {}}


def endpoint(state):
    return f"http://{HOST}:{state['port']}"


def identity(pid):
    """Check start time and full command before trusting a saved PID."""
    if not isinstance(pid, int) or pid < 2:
        raise ValueError("Invalid service PID")
    result = subprocess.run(
        ["/bin/ps", "-ww", "-p", str(pid), "-o", "lstart=,command="],
        text=True, capture_output=True, timeout=3, env={"LC_ALL": "C"})
    return result.stdout.strip() if result.returncode == 0 else ""


def running(state):
    live = {}
    for name in COMPONENTS:
        record = state["processes"].get(name)
        if record:
            pid, signature = record
            current = identity(pid)
            if current and current == signature:
                live[name] = pid
    return live


def healthy(state):
    if not SOCKET.is_socket():
        return False
    for port, path in [(state["relay"], "/health"), (state["port"], "/api/health")]:
        client = http.client.HTTPConnection(HOST, port, timeout=2)
        try:
            client.request("GET", path)
            response = client.getresponse()
            if response.status != 200:
                return False
            if path == "/api/health" and json.load(response).get("status") != "ok":
                return False
        except (OSError, http.client.HTTPException, ValueError):
            return False
        finally:
            client.close()
    return True


def status(state):
    live = running(state)
    for name in COMPONENTS:
        print(name, live.get(name, "stopped"))
    ready = len(live) == len(COMPONENTS) and healthy(state)
    print(endpoint(state), "healthy" if ready else "unhealthy" if live else "stopped")
    return 0 if ready else 1


def save(state):
    temporary = STATE.with_suffix(".tmp")
    temporary.write_text(json.dumps(state) + "\n")
    temporary.replace(STATE)


def stop(state):
    for name in COMPONENTS:
        pid = running(state).get(name)
        if not pid:
            continue
        os.kill(pid, signal.SIGTERM)
        deadline = time.monotonic() + 30
        while name in running(state):
            if time.monotonic() >= deadline:
                raise RuntimeError(f"Timed out stopping {name}")
            time.sleep(0.1)
    state["processes"] = {}
    save(state)


def gateway(state):
    # Share production routing, including separate streaming and media handling.
    routes = (PACKAGE / "nginx.conf").read_text()
    locations = {
        "127.0.0.1:9000": f'"unix:{SOCKET}"',
        "listen      80;": f'listen {HOST}:{state["port"]};',
        "127.0.0.1:5184": f'{HOST}:{state["relay"]}',
        "/var/www/morph": f'"{PACKAGE}/web"',
    }
    for original, replacement in locations.items():
        if original not in routes:
            raise RuntimeError(f"Missing nginx template setting: {original}")
        routes = routes.replace(original, replacement)
    config = RUN / "homebrew-nginx.conf"
    config.write_text(f"""daemon off;
pid run/homebrew-nginx.pid;
error_log log/nginx-error.log;
events {{ worker_connections 1024; }}
http {{
    include "{PACKAGE}/mime.types";
    access_log log/nginx-access.log;
    client_body_temp_path run/client;
    fastcgi_temp_path run/fastcgi;
    proxy_temp_path run/proxy;
    scgi_temp_path run/scgi;
    uwsgi_temp_path run/uwsgi;
    {routes}
}}
""")
    return [PACKAGE / "bin/nginx", "-p", ROOT, "-e", LOG / "nginx-error.log", "-c", config]


def start(state, credentials):
    live = running(state)
    if live:
        if len(live) == len(COMPONENTS) and healthy(state):
            return
        raise RuntimeError("Service partially running or unhealthy. Check logs before restarting.")
    if not STATE.exists() and any((ROOT / path).exists() for path in ("web.db", "current", "nginx.conf")):
        raise RuntimeError("Existing Web installation. Use its original service script.")
    if len(os.fsencode(SOCKET)) >= 104 or any(c in str(SOCKET) for c in '"$\\\n'):
        raise ValueError("Unsupported Unix socket path")
    preferred = {}
    for key, variable in [("port", "MORPH_WEB_PORT"), ("relay", "MORPH_CANVAS_PORT")]:
        value = os.environ.get(variable)
        if value is not None and (not value.isascii() or not value.isdecimal() or not 1 <= int(value) <= 65535):
            raise ValueError(f"Invalid {variable}")
        preferred[key] = int(value) if value is not None else state[key]

    def attempt(ports):
        candidate = dict(ports, processes={})
        commands = service_commands(candidate, credentials)
        # Mark ownership before the backend creates web.db. Only a healthy
        # launch commits the new port choices and process identities.
        if not STATE.exists():
            save(state)
        launch(candidate, commands)
        state.update(candidate)

    start_on_free_ports(preferred, attempt)


def service_commands(state, credentials):
    config = ROOT / "config.toml"
    if not config.exists():
        with config.open("x") as stream:
            stream.write('[model.text]\nprovider = "openai"\nmodel = "gpt-4o"\n'
                         'api_base = "https://api.openai.com/v1"\napi_key_env = "OPENAI_API_KEY"\n')
    basic = {k: os.environ[k] for k in ("HOME", "USER", "TMPDIR", "LANG", "PATH") if k in os.environ}
    backend = dict(os.environ)
    backend.update(credentials)
    backend.pop("MORPH_FCGI_TRUST_HDR", None)
    backend.update(MORPH_FCGI_LISTEN=f"unix:{SOCKET}", MORPH_FCGI_CONFIG=str(config),
                   MORPH_FCGI_DB=str(ROOT / "web.db"), MORPH_FCGI_RUNTIME_DIR=str(ROOT / "runtime"),
                   MORPH_FCGI_OUTPUT_DIR=str(ROOT / "output"), MORPH_FCGI_LOG_FILE=str(LOG / "fastcgi.log"))
    relay = dict(basic, MORPH_CANVAS_ORIGIN=endpoint(state), MORPH_CANVAS_PORT=str(state["relay"]))
    nginx = gateway(state)
    with (LOG / "fastcgi.log").open("ab") as log:
        subprocess.run([*nginx, "-t", "-q"], env=basic, check=True, timeout=5, stderr=log)
    return {
        "fastcgi": ([PACKAGE / "bin/morph-fastcgi"], backend),
        "canvas": ([PACKAGE / "bin/node", PACKAGE / "relay-dist/morph-canvas.cjs"], relay),
        "nginx": (nginx, basic),
    }


def launch(state, commands):
    children = {}
    try:
        for name, (command, env) in commands.items():
            with (LOG / "fastcgi.log").open("ab") as log:
                children[name] = subprocess.Popen(command, env=env, stdin=subprocess.DEVNULL,
                                                  stdout=log, stderr=log, start_new_session=True)
        deadline = time.monotonic() + 15
        while not healthy(state):
            if any(child.poll() is not None for child in children.values()):
                raise RuntimeError("Service process exited. Check fastcgi.log and nginx-error.log.")
            if time.monotonic() >= deadline:
                raise RuntimeError("Service startup timed out")
            time.sleep(0.1)
        for name, child in children.items():
            signature = identity(child.pid)
            if not signature or child.poll() is not None:
                raise RuntimeError(f"{name} exited during startup")
            state["processes"][name] = [child.pid, signature]
        save(state)
    except BaseException:
        for child in reversed(children.values()):
            child.terminate()
        for child in children.values():
            child.wait(timeout=25)
        raise


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("start", "stop", "restart", "status"), nargs="?", default="status")
    parser.add_argument("--credentials-stdin", action="store_true", help=argparse.SUPPRESS)
    args = parser.parse_args()
    action = args.action
    if args.credentials_stdin and action != "start":
        parser.error("Credential handoff requires start.")
    os.umask(0o077)
    existing = ROOT / "service"
    if existing.exists() or existing.is_symlink():
        if existing.samefile(__file__):
            raise RuntimeError("Recursive service link")
        os.execv(existing, [str(existing), *sys.argv[1:]])
    if action == "status" and not STATE.exists():
        return status(DEFAULTS)
    RUN.mkdir(parents=True, exist_ok=True)
    LOG.mkdir(exist_ok=True)
    os.chdir(ROOT)
    with (RUN / "service.lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        state = json.loads(STATE.read_text()) if STATE.exists() else DEFAULTS.copy()
        if action in ("stop", "restart") and STATE.exists():
            stop(state)
        if action == "stop":
            return 0
        if action != "status":
            credentials = {}
            if args.credentials_stdin:
                from morph_config_env import web_credentials
                credentials = web_credentials(ROOT / "config.toml", sys.stdin.buffer)
            start(state, credentials)
        return status(state)


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
        message = f"morph-web: {error}"
        if sys.argv[1:2] in (["start"], ["restart"]) and LOG.is_dir():
            with (LOG / "fastcgi.log").open("a") as log:
                print(message, file=log)
        sys.exit(message)
