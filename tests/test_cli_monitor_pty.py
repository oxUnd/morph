"""Exercise monitor delivery, watch renewal and download recovery through the CLI."""
from contextlib import contextmanager
import hashlib
import http.server
import json
from pathlib import Path
import shlex
import sqlite3
import sys
import tempfile
import threading
import time

from loopback_http import LoopbackHTTPServer
from test_cli_pty import Model, Terminal, pexpect, pyte
from test_cli_transcript_pty import AlternateScreen


def until(terminal, predicate, seconds=8):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        terminal.pump(.03)
        text = '\n'.join(terminal.screen.display)
        if predicate(text) and 2026 << 5 not in terminal.screen.mode:
            return text
    raise AssertionError(terminal.raw[-5000:])


def tool_call(release, name, arguments, identity):
    release.delta = {'tool_calls': [{
        'index': 0, 'id': identity, 'type': 'function',
        'function': {'name': name, 'arguments': json.dumps(arguments)}}]}
    release.set()


@contextmanager
def transfer_server(scenario):
    payload = bytes(range(256)) * 256
    stop = threading.Event()
    started = threading.Event()

    class Transfer(http.server.BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass

        def do_GET(self):
            self.send_response(200)
            self.send_header('Content-Length', str(len(payload)))
            self.end_headers()
            try:
                if self.path == '/fast':
                    self.wfile.write(payload)
                    return
                self.wfile.write(payload[:64])
                self.wfile.flush()
                started.set()
                if scenario != 'slow':
                    stop.wait(15)
                    return
                for offset in range(64, len(payload), 64):
                    if stop.wait(.05):
                        break
                    self.wfile.write(payload[offset:offset + 64])
                    self.wfile.flush()
            except (BrokenPipeError, ConnectionResetError):
                pass

    server = LoopbackHTTPServer(('127.0.0.1', 0), Transfer)
    server.daemon_threads = True
    worker = threading.Thread(target=server.serve_forever, daemon=True)
    worker.start()
    try:
        yield server.server_port, payload, started
    finally:
        stop.set()
        server.shutdown()
        server.server_close()
        worker.join()


def recovery_fixtures(directory, payload):
    # Run the documented watcher against real file growth, including slow growth.
    manual = (Path(__file__).resolve().parents[1] / 'docs/async-exec.md').read_text()
    watcher = manual.split('```python\n', 1)[1].split('```', 1)[0]
    settings = {
        'interval_seconds = 5.0': 'interval_seconds = .03',
        'stall_seconds = 90.0': 'stall_seconds = .4',
        'slow_window_seconds = 60.0': 'slow_window_seconds = .4',
        'minimum_bytes_per_second = 16 * 1024': 'minimum_bytes_per_second = 4096',
    }
    for old, new in settings.items():
        assert old in watcher, old
        watcher = watcher.replace(old, new)
    (directory / 'watch_download.py').write_text(watcher)
    (directory / 'download.py').write_text('''import sys
import urllib.request
with urllib.request.urlopen(sys.argv[1], timeout=10) as response:
    with open(sys.argv[2], 'wb', buffering=0) as output:
        while True:
            chunk = response.read(64)
            if not chunk:
                break
            output.write(chunk)
''')
    (directory / 'verify_download.py').write_text(f'''import hashlib
import os
from pathlib import Path
artifact = Path('download.retry')
assert hashlib.sha256(artifact.read_bytes()).hexdigest() == {hashlib.sha256(payload).hexdigest()!r}
os.replace(artifact, 'download.bin')
print('RECOVERY_VERIFIED')
''')


def job_by_description(directory, description):
    with sqlite3.connect(directory / 'data.db') as database:
        rows = database.execute('SELECT process_id,data_json FROM process_jobs').fetchall()
    return next((identity, json.loads(raw)) for identity, raw in rows
                if json.loads(raw)['description'] == description)


def exercise(driver, port, width, mode, scenario='stalled'):
    with tempfile.TemporaryDirectory(prefix='morph-monitor-pty-') as temporary, \
            transfer_server(scenario) as (transfer_port, payload, started):
        directory = Path(temporary)
        recovery_fixtures(directory, payload)
        python = shlex.quote(sys.executable)
        terminal = Terminal(driver, directory, port, hooks_enabled=False,
                            extra_config='\n[permissions]\naccess="full"\n'
                                         'approval="never"\nreviewer="user"\n')
        terminal.child.setwinsize(30, width)
        terminal.screen = AlternateScreen(width, 30)
        terminal.stream = pyte.Stream(terminal.screen)
        releases = []
        try:
            terminal.wait_for_composer()
            terminal.send('Download and verify the artifact, recovering if necessary\r')
            _, release = terminal.request()
            releases.append(release)
            tool_call(release, 'exec', {
                'command': f'{python} download.py http://127.0.0.1:{transfer_port}/initial download.part',
                'description': 'Held download', 'background': True, 'yield_time_ms': 0}, 'download')
            _, release = terminal.request()
            releases.append(release)
            assert started.wait(3), 'initial transfer did not start'
            target, _ = job_by_description(directory, 'Held download')
            watch = {
                'command': 'while [ ! -f begin-watch ]; do sleep .02; done; '
                           f'{python} watch_download.py',
                'description': 'Watch download progress', 'timeout_ms': 5000}
            if scenario == 'renewal':
                tool_call(release, 'monitor', {
                    'command': 'sleep 10', 'timeout_ms': 100,
                    'description': 'Expiring download watch'}, 'expiring-watch')
                body, release = terminal.request()
                releases.append(release)
                observations = '\n'.join(str(message.get('content', ''))
                                         for message in body['messages'])
                if '"kind":"ended"' not in observations:
                    tool_call(release, 'background', {
                        'session_id': target, 'action': 'wait', 'wait_ms': 3000}, 'await-expired-watch')
                    body, release = terminal.request()
                    releases.append(release)
                observations = '\n'.join(str(message.get('content', ''))
                                         for message in body['messages'])
                assert '"kind":"ended"' in observations, observations[-5000:]
                assert 'renew' in observations.lower(), observations[-5000:]
                assert job_by_description(directory, 'Held download')[1]['status'] == 'running'
            tool_call(release, 'monitor', watch, 'watch-download')
            _, release = terminal.request()
            releases.append(release)
            if mode == 'explicit':
                tool_call(release, 'background', {
                    'session_id': target, 'action': 'wait', 'wait_ms': 10000}, 'wait-download')
            else:
                release.delta = {'content': 'Premature completion candidate.'}
                release.set()
            until(terminal, lambda text: 'Waiting for background job' in text)
            terminal.send('monitor draft')
            until(terminal, lambda text: 'monitor draft' in text)
            assert not (directory / 'download.bin').exists()
            assert Model.requests.empty(), 'wait must remain held until the observation'
            (directory / 'begin-watch').touch()
            body, release = terminal.request()
            releases.append(release)
            observations = '\n'.join(str(message.get('content', ''))
                                     for message in body['messages'])
            anomaly = 'Transfer too slow:' if scenario == 'slow' else 'Transfer stalled:'
            assert anomaly in observations, observations[-5000:]
            assert 'monitor_events' in observations or 'record_type' in observations
            partial_size = (directory / 'download.part').stat().st_size
            assert 0 < partial_size < len(payload), partial_size
            assert job_by_description(directory, 'Held download')[1]['status'] == 'running'
            assert 'monitor draft' in '\n'.join(terminal.screen.display)
            assert 'Worked for' not in '\n'.join(terminal.screen.display)
            tool_call(release, 'background', {
                'session_id': target, 'action': 'kill'}, 'stop-old-download')
            _, release = terminal.request()
            releases.append(release)
            tool_call(release, 'background', {
                'session_id': target, 'action': 'wait', 'wait_ms': 3000}, 'confirm-old-download-stopped')
            _, release = terminal.request()
            releases.append(release)
            assert job_by_description(directory, 'Held download')[1]['status'] == 'killed'
            tool_call(release, 'exec', {
                'command': f'{python} download.py http://127.0.0.1:{transfer_port}/fast download.retry',
                'description': 'Download from alternate source', 'background': True}, 'retry-download')
            _, release = terminal.request()
            releases.append(release)
            replacement, _ = job_by_description(directory, 'Download from alternate source')
            tool_call(release, 'background', {
                'session_id': replacement, 'action': 'wait', 'wait_ms': 3000}, 'finish-replacement')
            _, release = terminal.request()
            releases.append(release)
            tool_call(release, 'exec', {
                'command': f'{python} verify_download.py', 'yield_time_ms': 3000}, 'verify-artifact')
            body, release = terminal.request()
            releases.append(release)
            assert any('RECOVERY_VERIFIED' in str(message.get('content', ''))
                       for message in body['messages']), body
            assert (directory / 'download.bin').read_bytes() == payload
            release.delta = {'content': 'Monitor recovery verified.'}
            release.set()
            until(terminal, lambda text: 'Worked for' in text)
            assert not terminal.duplicate_prompts, terminal.duplicate_prompts
            terminal.send('\x15\x04')
            terminal.child.expect(pexpect.EOF, timeout=5)
            terminal.child.close()
            assert terminal.child.exitstatus == 0, terminal.raw[-4000:]
            print(f'PASS monitor recovery: width={width}, mode={mode}, scenario={scenario}', flush=True)
        finally:
            for release in releases:
                release.set()
            if terminal.child.isalive():
                terminal.child.close(force=True)


def exercise_idle(driver, port, width):
    with tempfile.TemporaryDirectory(prefix='morph-monitor-idle-') as temporary:
        directory = Path(temporary)
        terminal = Terminal(driver, directory, port, hooks_enabled=False,
                            extra_config='\n[permissions]\naccess="full"\n'
                                         'approval="never"\nreviewer="user"\n')
        terminal.child.setwinsize(30, width)
        terminal.screen = AlternateScreen(width, 30)
        terminal.stream = pyte.Stream(terminal.screen)
        releases = []
        try:
            terminal.wait_for_composer()
            terminal.send('Watch for a log event and let me keep typing\r')
            _, release = terminal.request()
            releases.append(release)
            tool_call(release, 'monitor', {
                'command': 'while [ ! -f release-notification ]; do sleep .05; done; '
                           "printf 'INDEPENDENT_LOG_EVENT\n'; sleep 20",
                'description': 'Watch application log'}, 'independent-watch')
            _, release = terminal.request()
            releases.append(release)
            release.delta = {'content': 'Watching the application log.'}
            release.set()
            until(terminal, lambda text: 'Worked for' in text)
            terminal.send('idle monitor draft')
            until(terminal, lambda text: 'idle monitor draft' in text)
            assert Model.requests.empty(), 'a quiet monitor must not poll the model'
            (directory / 'release-notification').touch()
            body, release = terminal.request()
            releases.append(release)
            observations = '\n'.join(str(message.get('content', ''))
                                     for message in body['messages'])
            assert 'INDEPENDENT_LOG_EVENT' in observations, observations[-5000:]
            assert 'record_type' in observations and 'monitor' in observations
            assert 'idle monitor draft' in '\n'.join(terminal.screen.display)
            # Keep the backend held while verifying edits in the notification turn.
            terminal.child.send('\x7fZ')
            until(terminal, lambda text: 'idle monitor drafZ' in text)
            assert not release.is_set()
            release.delta = {'content': 'Observed the application log event.'}
            release.set()
            until(terminal, lambda text: 'Observed the application log event.' in text
                  and 'Worked for' in text)
            with sqlite3.connect(directory / 'data.db') as database:
                users = database.execute("SELECT content FROM messages WHERE role='user'").fetchall()
            assert not any('Runtime monitor notifications' in text for (text,) in users), users
            assert not terminal.duplicate_prompts, terminal.duplicate_prompts
            terminal.send('\x15\x04')
            terminal.child.expect(pexpect.EOF, timeout=5)
            terminal.child.close()
            assert terminal.child.exitstatus == 0, terminal.raw[-4000:]
            print(f'PASS independent idle monitor: width={width}', flush=True)
        finally:
            for release in releases:
                release.set()
            if terminal.child.isalive():
                terminal.child.close(force=True)


def main():
    server = LoopbackHTTPServer(('127.0.0.1', 0), Model)
    server.daemon_threads = True
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        for width in (120, 80, 60):
            for mode in ('explicit', 'automatic'):
                exercise(Path(sys.argv[1]).resolve(), server.server_port, width, mode)
            for scenario in ('slow', 'renewal'):
                exercise(Path(sys.argv[1]).resolve(), server.server_port, width, 'explicit', scenario)
            exercise_idle(Path(sys.argv[1]).resolve(), server.server_port, width)
    finally:
        server.shutdown()
        server.server_close()


if __name__ == '__main__':
    main()
