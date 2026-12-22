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


EMPTY_TITLE = 'Try asking'
EXAMPLES = ('How does this project start up?', 'Review my changes for bugs.',
            'Run the tests and fix any failures.')
COMMANDS = ('/help', '/resume', '/skills', '/agents')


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


def click(terminal, row, text):
    column = terminal.screen.display[row].rindex(text) + 1
    terminal.child.send(f'\x1b[<0;{column};{row + 1}M\x1b[<0;{column};{row + 1}m')


def assert_tips_background(terminal, color):
    screen = terminal.screen
    top = next(y for y, row in enumerate(screen.display) if '┌ Tips ' in row)
    left = screen.display[top].index('┌ Tips ')
    right = screen.display[top].index('┐', left)
    bottom = next(y for y in range(top + 1, screen.lines) if screen.buffer[y][left].data == '└')
    expected = '303030' if color else 'default'
    for y in range(top, bottom + 1):
        for x in range(left, right + 1):
            cell = screen.buffer[y][x]
            assert cell.bg == expected, (y, x, cell, screen.display[y])


def check_empty_actions(terminal, *, color):
    wait_for(terminal, lambda: EMPTY_TITLE in '\n'.join(terminal.screen.display))
    rows = terminal.screen.display
    title = next(i for i, row in enumerate(rows) if EMPTY_TITLE in row)
    assert not rows[title + 1].strip(), rows
    example_rows = range(title + 2, title + 2 + len(EXAMPLES))
    for row, text in zip(example_rows, EXAMPLES):
        assert rows[row].strip() == '· ' + text, rows
    assert not rows[-2].strip(), rows
    assert rows[-3][2:].rstrip() == 'Ask morph anything...', rows
    assert 'perm: ' in rows[-1], rows
    assert rows[-1].rstrip().endswith('? Ctrl+K' if terminal.screen.columns >= 60 else '?'), rows
    assert not any(command in '\n'.join(rows) for command in COMMANDS), rows

    with StartupModel.lock:
        requests = len(StartupModel.requests)
    for row, text in zip(example_rows, EXAMPLES):
        click(terminal, row, text)
        wait_for(terminal, lambda: terminal.screen.display[-3].rstrip() in
                 ('› ' + text, '> ' + text))
        assert EMPTY_TITLE in terminal.screen.display[title]
        if text == EXAMPLES[0]:
            terminal.child.send(' Why?')
            wait_for(terminal, lambda: text + ' Why?' in terminal.screen.display[-3])
            click(terminal, row, '·')
            wait_for(terminal, lambda: terminal.screen.display[-3].rstrip() in
                     ('› ' + text, '> ' + text))
    for text in COMMANDS:
        click(terminal, len(rows) - 1, '?')
        wait_for(terminal, lambda: any('See all commands' in r for r in terminal.screen.display))
        assert_tips_background(terminal, color)
        row = next(i for i, r in enumerate(terminal.screen.display) if text in r and '│' in r)
        click(terminal, row, text)
        wait_for(terminal, lambda: terminal.screen.display[-3].rstrip() in
                 ('› ' + text, '> ' + text) and
                 not any('See all commands' in r for r in terminal.screen.display))
    with StartupModel.lock:
        assert len(StartupModel.requests) == requests, 'empty action executed a model request'
    terminal.send('\x15')


def check_help_position(terminal, start, title_row):
    frames = terminal.published_frames[start:]
    assert frames, 'expected a published terminal update'
    for frame, _ in frames:
        rows = frame.splitlines()
        assert [i for i, row in enumerate(rows) if EMPTY_TITLE in row] == [title_row], frame
    rows = terminal.screen.display
    assert rows[title_row].strip() == EMPTY_TITLE, '\n'.join(rows)
    assert rows[-3].startswith(('› ', '> ')), '\n'.join(rows)


def check_new_session_layout(terminal, columns):
    # The first explicit session keeps the startup banner. Later feeds have
    # just the help card with its one-row top margin.
    terminal.child.setwinsize(62, columns)
    terminal.screen.resize(lines=62, columns=columns)
    wait_for(terminal, lambda: terminal.screen.display[-3].startswith(('› ', '> ')))
    startup_row = next(i for i, row in enumerate(terminal.screen.display)
                       if EMPTY_TITLE in row)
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
                                    extra_env={'MORPH_DEBUG': '1', 'NO_COLOR': ''},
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
                    check_empty_actions(terminal, color=True)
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
                    assert EMPTY_TITLE not in '\n'.join(terminal.screen.display)
                    assert terminal.screen.display[-1].rstrip().endswith('? Ctrl+K')
                    assert 'or / for commands' in terminal.screen.display[-3]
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
                        check_empty_actions(terminal, color=True)
                        assert '\n'.join(terminal.screen.display).count(EMPTY_TITLE) == 1
                    terminal.send(f'/switch {original_id}\r')
                    wait_for(terminal, lambda: 'EMPTY_SESSION_FIRST_TURN_OK' in
                             '\n'.join(terminal.screen.display))
                    assert EMPTY_TITLE not in '\n'.join(terminal.screen.display)
                    assert terminal.screen.display[-1].rstrip().endswith('? Ctrl+K')
                    assert 'or / for commands' in terminal.screen.display[-3]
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
                check_empty_actions(terminal, color=False)
                check_new_session_layout(terminal, 60)
                terminal.child.setwinsize(48, 40)
                terminal.screen.resize(lines=48, columns=40)
                wait_for(terminal, lambda: terminal.screen.display[-1].rstrip().endswith('?'))
                check_empty_actions(terminal, color=False)
                for i, row in enumerate(terminal.screen.display):
                    if row.strip().startswith('· ') or 'perm: ' in row:
                        assert all(cell.fg == 'default' and cell.bg == 'default'
                                   for cell in terminal.screen.buffer[i].values())
                terminal.send('keep my draft')
                for height, width in ((24, 23), (24, 24), (24, 40), (24, 59), (24, 60),
                                      (11, 60), (12, 80)):
                    terminal.child.setwinsize(height, width)
                    terminal.screen.resize(lines=height, columns=width)
                    wait_for(terminal, lambda: terminal.screen.display[-3].rstrip() ==
                             '> keep my draft' and terminal.screen.cursor.y == height - 3
                             and ('Ctrl+K' in terminal.screen.display[-1]) == (width >= 60)
                             and ('?' in terminal.screen.display[-1]) == (width >= 24))
                    assert not terminal.screen.display[-2].strip(), terminal.screen.display
                    assert 'perm: ' in terminal.screen.display[-1], terminal.screen.display
                terminal.send('\x15')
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
