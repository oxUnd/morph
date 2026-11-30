"""Monitor observations must reach the model while the target remains held."""
import json
from pathlib import Path
import queue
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


def exercise(driver, port, width, mode):
    with tempfile.TemporaryDirectory(prefix='morph-monitor-pty-') as temporary:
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
            terminal.send('Monitor a stalled download\r')
            _, release = terminal.request()
            releases.append(release)
            tool_call(release, 'exec', {
                'command': 'while [ ! -f release-target ]; do sleep .05; done; printf TARGET_DONE',
                'description': 'Held download', 'background': True, 'yield_time_ms': 0}, 'download')
            _, release = terminal.request()
            releases.append(release)
            with sqlite3.connect(directory / 'data.db') as database:
                rows = database.execute('SELECT process_id,data_json FROM process_jobs').fetchall()
            target = next(identity for identity, raw in rows
                          if json.loads(raw)['description'] == 'Held download')
            tool_call(release, 'monitor', {
                'command': 'while [ ! -f report-stall ]; do sleep .05; done; '
                           "printf 'DOWNLOAD_STALLED\n'; sleep 10",
                'description': 'Watch download progress'}, 'watch-download')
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
            assert not (directory / 'release-target').exists()
            assert Model.requests.empty(), 'wait must remain held until the observation'
            (directory / 'report-stall').touch()
            body, release = terminal.request()
            releases.append(release)
            observations = '\n'.join(str(message.get('content', ''))
                                     for message in body['messages'])
            assert 'DOWNLOAD_STALLED' in observations, observations[-5000:]
            assert 'monitor_events' in observations or 'record_type' in observations
            assert not (directory / 'release-target').exists()
            assert 'monitor draft' in '\n'.join(terminal.screen.display)
            assert 'Worked for' not in '\n'.join(terminal.screen.display)
            (directory / 'release-target').touch()
            tool_call(release, 'background', {
                'session_id': target, 'action': 'wait', 'wait_ms': 3000}, 'finish-download')
            deadline = time.monotonic() + 8
            while time.monotonic() < deadline:
                terminal.pump(.03)
                try:
                    _, finished = Model.requests.get_nowait()
                    releases.append(finished)
                    finished.delta = {'content': 'Monitor verified.'}
                    finished.set()
                except queue.Empty:
                    pass
                if 'Worked for' in '\n'.join(terminal.screen.display):
                    break
            else:
                raise AssertionError(terminal.raw[-5000:])
            assert not terminal.duplicate_prompts, terminal.duplicate_prompts
            terminal.send('\x15\x04')
            terminal.child.expect(pexpect.EOF, timeout=5)
            terminal.child.close()
            assert terminal.child.exitstatus == 0, terminal.raw[-4000:]
            print(f'PASS monitor wake: width={width}, mode={mode}', flush=True)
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
            exercise_idle(Path(sys.argv[1]).resolve(), server.server_port, width)
    finally:
        server.shutdown()
        server.server_close()


if __name__ == '__main__':
    main()
