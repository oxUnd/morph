"""Start the production CLI with no sessions and exercise its idle polling."""
import http.server
from loopback_http import LoopbackHTTPServer
import json
import re
from pathlib import Path
import sqlite3
import sys
import tempfile
import threading
import time

from test_cli_pty import Terminal


class StartupModel(http.server.BaseHTTPRequestHandler):
    requests = []
    mcp_methods = []
    lock = threading.Lock()

    def log_message(self, *args):
        pass

    def do_POST(self):
        body = json.loads(self.rfile.read(int(self.headers['Content-Length'])))
        if self.path == '/mcp':
            method = body.get('method')
            with self.lock:
                self.mcp_methods.append(method)
            if method == 'server/discover':
                self.send_response(400)
                payload = {'error': {'code': -32601, 'message': 'Method not found'}}
            else:
                self.send_response(200)
                payload = {'jsonrpc': '2.0', 'id': body.get('id'), 'result': {
                    'protocolVersion': '2025-06-18', 'capabilities': {},
                    'serverInfo': {'name': 'startup-legacy', 'version': '1'}}}
            self.send_header('Content-Type', 'application/json')
            self.end_headers()
            if 'id' in body or method == 'server/discover':
                self.wfile.write(json.dumps(payload).encode())
            self.wfile.flush()
            return
        with self.lock:
            self.requests.append(body)
        systems = [message.get('content', '') for message in body.get('messages', [])
                   if message.get('role') == 'system']
        content = ('{"title":"Startup regression"}' if any(
            text.startswith("Summarize the user's underlying task") for text in systems)
            else 'EMPTY_SESSION_FIRST_TURN_OK')
        self.send_response(200)
        self.send_header('Content-Type', 'text/event-stream')
        self.end_headers()
        chunk = {'choices': [{'index': 0, 'delta': {'content': content}}]}
        self.wfile.write(('data: ' + json.dumps(chunk) + '\n\n').encode())
        self.wfile.write(b'data: {"choices":[{"index":0,"delta":{},'
                        b'"finish_reason":"stop"}]}\n\ndata: [DONE]\n\n')
        self.wfile.flush()


def assert_quiet(terminal, database):
    assert terminal.child.isalive(), terminal.raw[-4000:]
    for error in ('MORPH_RETURN:', 'MORPH_SET_ERR:', 'Error trace:', 'database error',
                  'No message available', 'No message available on STREAM',
                  'Generating recap', 'Recap:'):
        assert error not in terminal.raw, terminal.raw[-4000:]
    with StartupModel.lock:
        assert not StartupModel.requests, StartupModel.requests
    with sqlite3.connect(database) as db:
        assert db.execute('SELECT COUNT(*) FROM sessions').fetchone()[0] == 0
        assert db.execute('SELECT COUNT(*) FROM messages').fetchone()[0] == 0
    assert not any('#' in row for row in terminal.screen.display if 'perm: ' in row)


def wait_for(terminal, predicate):
    deadline = time.monotonic() + 8
    while time.monotonic() < deadline:
        terminal.pump(.05)
        if predicate():
            return
    raise AssertionError('\n'.join(terminal.screen.display))


def check_empty_actions(terminal):
    wait_for(terminal, lambda: 'Start a new task' in '\n'.join(terminal.screen.display))
    actions = (('/help', 'Explore commands'), ('/resume', 'Continue a previous'),
               ('/skills', 'Browse available'), ('/agents', 'View your sub-agents'))
    with StartupModel.lock:
        requests = len(StartupModel.requests)
    for command, description in actions:
        rows = terminal.screen.display
        row = next(i for i, text in enumerate(rows) if description in text)
        column = rows[row].index(command) + 1
        terminal.send(f'\x1b[<0;{column};{row + 1}M\x1b[<0;{column};{row + 1}m')
        wait_for(terminal, lambda: any(text.startswith(('› ', '> ')) and command in text
                                      for text in terminal.screen.display))
        assert 'Start a new task' in '\n'.join(terminal.screen.display)
    with StartupModel.lock:
        assert len(StartupModel.requests) == requests, 'empty action executed a model request'
    terminal.send('\x15')


def check_help_position(terminal, start, title_row):
    frames = terminal.published_frames[start:]
    assert frames, 'expected a published terminal update'
    for frame, _ in frames:
        rows = frame.splitlines()
        assert [i for i, row in enumerate(rows) if 'Start a new task' in row] == [title_row], frame
    rows = terminal.screen.display
    assert rows[title_row].strip() == 'Start a new task', '\n'.join(rows)
    assert rows[-3].startswith(('› ', '> ')), '\n'.join(rows)


def check_new_session_layout(terminal, columns):
    # The first explicit session keeps the startup banner. Later feeds have
    # just the help card with its one-row top margin.
    terminal.child.setwinsize(62, columns)
    terminal.screen.resize(lines=62, columns=columns)
    wait_for(terminal, lambda: terminal.screen.display[-3].startswith(('› ', '> ')))
    startup_row = next(i for i, row in enumerate(terminal.screen.display)
                       if 'Start a new task' in row)
    for command, name, title_row in (('/new', 'First', startup_row), ('/new', 'Next', 1),
                                     ('/n', 'Alias', 1)):
        start = len(terminal.published_frames)
        terminal.send(f'{command} {name}\r')
        wait_for(terminal, lambda: f'created and switched to session: {name}' in
                 '\n'.join(terminal.screen.display))
        check_help_position(terminal, start, title_row)
        assert terminal.screen.display[-8].rstrip() == f'{command} {name}', terminal.screen.display

    start = len(terminal.published_frames)
    terminal.send('/rename Renamed\r')
    wait_for(terminal, lambda: 'session renamed to: Renamed' in '\n'.join(terminal.screen.display))
    terminal.send('unsent draft')
    check_help_position(terminal, start, 1)
    for height in (24, 48):
        start = len(terminal.published_frames)
        terminal.child.setwinsize(height, columns)
        terminal.screen.resize(lines=height, columns=columns)
        # A pending footer update can still use the old geometry. Start with
        # the first frame positioning the caret at the resized composer.
        wait_for(terminal, lambda: any(y == height - 3
                                       for _, y in terminal.published_frames[start:]))
        resized = next(i for i, (_, y) in enumerate(terminal.published_frames[start:], start)
                       if y == height - 3)
        check_help_position(terminal, resized, 1)
        assert 'unsent draft' in terminal.screen.display[-3]
    terminal.send('\x15')


def main():
    binary = Path(sys.argv[1]).resolve()
    server = LoopbackHTTPServer(('127.0.0.1', 0), StartupModel)
    server.daemon_threads = True
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        for columns in (120, 80, 60):
            with tempfile.TemporaryDirectory(prefix='morph-empty-startup-') as temp:
                directory = Path(temp)
                with StartupModel.lock:
                    StartupModel.requests.clear()
                    StartupModel.mcp_methods.clear()
                mcp_config = f'''\n[[mcp.servers]]
name = "startup-legacy"
transport = "http"
url = "http://127.0.0.1:{server.server_port}/mcp"
auto_connect = true
'''
                terminal = Terminal(binary, directory, server.server_port,
                                    hooks_enabled=False, production=True,
                                    extra_env={'MORPH_DEBUG': '1'},
                                    extra_config=mcp_config)
                database = directory / 'home/.morph/data.db'
                try:
                    terminal.child.setwinsize(24, columns)
                    terminal.screen.resize(lines=24, columns=columns)
                    deadline = time.monotonic() + 8
                    while ('\x1b[?1004h' not in terminal.raw or not database.exists()):
                        assert time.monotonic() < deadline, terminal.raw[-4000:]
                        terminal.pump(.1)
                    terminal.pump(2.2)
                    assert_quiet(terminal, database)
                    with StartupModel.lock:
                        assert StartupModel.mcp_methods == [
                            'server/discover', 'initialize', 'notifications/initialized'
                        ], StartupModel.mcp_methods
                    log = (directory / 'home/.morph/log/agent.log').read_text()
                    assert 'Error trace: protocol error' in log, log[-3000:]
                    assert 'src/mcp/mcp_protocol.c:' in log, log[-3000:]
                    screen = terminal.snapshot(f'empty startup at {columns} columns')
                    assert '0 / 128k' in screen, screen
                    check_empty_actions(terminal)
                    terminal.send('unsent startup draft')
                    terminal.send('\x1b[O')
                    terminal.pump(2.2)
                    assert_quiet(terminal, database)
                    terminal.send('\x1b[I')
                    screen = terminal.snapshot('focus return preserves empty session draft')
                    assert 'unsent startup draft' in screen, screen
                    assert_quiet(terminal, database)
                    terminal.send('\x15Check the startup flow\r')
                    deadline = time.monotonic() + 8
                    while 'EMPTY_SESSION_FIRST_TURN_OK' not in terminal.raw:
                        assert time.monotonic() < deadline, terminal.raw[-4000:]
                        terminal.pump(.1)
                    terminal.pump(1.2)
                    assert 'Start a new task' not in '\n'.join(terminal.screen.display)
                    with sqlite3.connect(database) as db:
                        assert db.execute('SELECT COUNT(*) FROM sessions').fetchone()[0] == 1
                        assert db.execute("SELECT COUNT(*) FROM messages WHERE role='user'"
                                          ).fetchone()[0] == 1
                        assert db.execute("SELECT COUNT(*) FROM messages WHERE role='assistant'"
                                          ).fetchone()[0] == 1
                    with StartupModel.lock:
                        requests = list(StartupModel.requests)
                    assert requests
                    assert not any('brief catch-up' in message.get('content', '')
                                   for body in requests for message in body.get('messages', []))
                    assert 'MORPH_RETURN:' not in terminal.raw, terminal.raw[-4000:]
                    assert not terminal.duplicate_prompts
                    original_id = re.search(r'#([0-9a-f]{8})',
                                            '\n'.join(terminal.screen.display)).group(1)
                    for _ in range(2):
                        start = len(terminal.published_frames)
                        terminal.send('/new\r')
                        wait_for(terminal, lambda: 'created and switched to session: new_' in
                                 '\n'.join(terminal.screen.display))
                        check_help_position(terminal, start, 1)
                        check_empty_actions(terminal)
                        assert '\n'.join(terminal.screen.display).count('Start a new task') == 1
                    terminal.send(f'/switch {original_id}\r')
                    wait_for(terminal, lambda: 'EMPTY_SESSION_FIRST_TURN_OK' in
                             '\n'.join(terminal.screen.display))
                    assert 'Start a new task' not in '\n'.join(terminal.screen.display)
                    terminal.send('/quit\r')
                    terminal.child.expect(__import__('pexpect').EOF, timeout=10)
                    terminal.child.close()
                    assert terminal.child.exitstatus == 0
                finally:
                    terminal.child.close(force=True)
        with tempfile.TemporaryDirectory(prefix='morph-empty-no-color-') as temp:
            terminal = Terminal(binary, Path(temp), server.server_port,
                                hooks_enabled=False, production=True,
                                extra_env={'NO_COLOR': '1'}, extra_arguments=('--no-color',))
            try:
                terminal.child.setwinsize(24, 60)
                terminal.screen.resize(lines=24, columns=60)
                terminal.wait_for_composer()
                check_empty_actions(terminal)
                check_new_session_layout(terminal, 60)
                row = next(i for i, text in enumerate(terminal.screen.display)
                           if 'Explore commands' in text)
                assert all(cell.fg == 'default' and cell.bg == 'default'
                           for cell in terminal.screen.buffer[row].values())
                terminal.send('/quit\r')
                terminal.child.expect(__import__('pexpect').EOF, timeout=10)
                terminal.child.close()
                assert terminal.child.exitstatus == 0
            finally:
                terminal.child.close(force=True)
    finally:
        server.shutdown()
        server.server_close()


if __name__ == '__main__':
    main()
