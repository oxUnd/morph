"""Real PTY + delayed local SSE model regression.

Run: python3 -m pip install pexpect pyte
     python3 tests/test_cli_pty.py build/bin/morph-cli-pty-driver
"""
from loopback_http import LoopbackHTTPServer
from cli_inline_test_support import is_empty_composer
import http.server
import json
import os
from pathlib import Path
import queue
import re
import signal
import sqlite3
import subprocess
import sys
import tempfile
import threading
import time

try:
    import pexpect
    import pyte
except ImportError:
    print('PTY tests require pexpect and pyte; see tests/test_cli_pty.py')
    sys.exit(77)


class Model(http.server.BaseHTTPRequestHandler):
    requests = queue.Queue()

    def log_message(self, *args):
        pass

    def do_POST(self):
        body = json.loads(self.rfile.read(int(self.headers['Content-Length'])))
        release = threading.Event()
        is_title = any(message.get('role') == 'system' and
                       message.get('content', '').startswith("Summarize the user's underlying task")
                       for message in body.get('messages', []))
        if is_title:
            release.delta = {'content': '{"title":"PTY session"}'}
            release.set()
        else:
            self.requests.put((body, release))
        self.send_response(200)
        self.send_header('Content-Type', 'text/event-stream')
        self.end_headers()
        try:
            self.wfile.write(b': waiting\n\n')
            self.wfile.flush()
            deadline = time.monotonic() + 15
            chunks = 0
            while not release.wait(0.2) and time.monotonic() < deadline:
                if chunks < 3:
                    chunk = {'choices': [{'index': 0, 'delta': {
                        'content': f'Live output {chunks}.\n\n'}}]}
                    self.wfile.write(('data: ' + json.dumps(chunk) + '\n\n').encode())
                    self.wfile.flush()
                    chunks += 1
            payload = {'choices': [{'index': 0, 'delta': getattr(release, 'delta', {'content': 'UPDATED ANSWER'}),
                                    'finish_reason': None}]}
            self.wfile.write(('data: ' + json.dumps(payload) + '\n\n').encode())
            self.wfile.write(b'data: {"choices":[{"index":0,"delta":{},"finish_reason":"stop"}]}\n\ndata: [DONE]\n\n')
            self.wfile.flush()
        except (BrokenPipeError, ConnectionResetError):
            pass


def terminal_environment(directory, extra=None):
    # Each PTY owns its home and terminal capabilities, including when tests
    # run inside a terminal that supports native graphics or custom hooks.
    # Local peers bypass proxies so transport failures reach the actual client.
    home = directory / 'home'
    home.mkdir(exist_ok=True)
    environment = {key: value for key, value in os.environ.items()
                   if key not in ('TERM_PROGRAM', 'KITTY_WINDOW_ID', 'ITERM_PROFILE',
                                  'WT_SESSION')}
    environment.update(HOME=str(home), TERM='xterm-256color',
                       MORPH_PTY_API_KEY='local-test',
                       NO_PROXY='127.0.0.1,localhost,::1',
                       no_proxy='127.0.0.1,localhost,::1')
    environment.update(extra or {})
    return environment


class Terminal:
    def __init__(self, driver, directory, port, extra_env=None, memory_enabled=False,
                 hooks_enabled=True, production=False, extra_config='', extra_arguments=(),
                 memory_save_tasks=False, retry_count=0):
        config = directory / 'config.toml'
        config.write_text(f'''[general]
output_dir = "{directory}/output"
[features]
hooks = {str(hooks_enabled).lower()}
[memory]
enabled = {str(memory_enabled).lower()}
learn_from_chats_enabled = false
save_tasks_enabled = {str(memory_save_tasks).lower()}
[model.text]
provider = "openai"
model = "pty-test"
api_base = "http://127.0.0.1:{port}/v1"
api_key_env = "MORPH_PTY_API_KEY"
retry_count = {retry_count}
''' + extra_config)
        arguments = (['-c', str(config), '-w', str(directory)] if production else
                     [str(config), str(directory), str(directory / 'data.db')])
        arguments += list(extra_arguments)
        self.fast_recap = bool(extra_env and extra_env.get('MORPH_PTY_ADVANCE_RECAP') == '1')
        self.child = pexpect.spawn(str(driver), arguments,
                                   env=terminal_environment(directory, extra_env),
                                   encoding='utf-8', dimensions=(24, 80), timeout=8)
        self.screen = pyte.Screen(80, 24)
        self.stream = pyte.Stream(self.screen)
        self.duplicate_prompts = []
        self.raw = ''
        self.snapshots = []
        self.queued_states = []

    def pump(self, duration=0.3):
        until = time.monotonic() + duration
        while time.monotonic() < until:
            try:
                data = self.child.read_nonblocking(65536, timeout=0.03)
            except pexpect.TIMEOUT:
                continue
            except pexpect.EOF:
                return
            self.raw += data
            # A retained renderer emits differences, so reconstruct each complete
            # synchronized frame before asserting stable composer/footer geometry.
            if not hasattr(self, 'published_frames'):
                self.published_frames = []
                self.frame_tail = ''
            combined = self.frame_tail + data
            consumed = 0
            for boundary in re.finditer(r'\x1b\[\?2026l', combined):
                end = boundary.end() - len(self.frame_tail)
                if end <= 0:
                    continue
                self.stream.feed(data[consumed:end])
                self.published_frames.append(('\n'.join(self.screen.display),
                                               self.screen.cursor.y))
                consumed = end
            self.stream.feed(data[consumed:])
            self.frame_tail = combined[-8:]
            # PTY reads may split a synchronized update between replacing a wide
            # glyph and its continuation cell. Only published rows are observable.
            if 2026 << 5 in self.screen.mode:
                continue
            screen = '\n'.join(self.screen.display)
            if 'Messages queued' in screen:
                self.queued_states.append(screen)
            if any(row.count('›') > 1 for row in self.screen.display):
                self.duplicate_prompts.append('\n'.join(self.screen.display))

    def snapshot(self, label):
        self.pump()
        # xterm publishes synchronized updates only after private mode 2026 ends.
        # A PTY read can stop between clearing a frame and repainting its contents.
        deadline = time.monotonic() + 5
        while 2026 << 5 in self.screen.mode:
            assert time.monotonic() < deadline, 'synchronized terminal update did not finish'
            self.pump(.03)
        text = '\n'.join(self.screen.display)
        self.snapshots.append((label, text))
        print('checked:', label, flush=True)
        assert sum(is_empty_composer(row)
                   for row in text.splitlines()) <= 1, text
        return text

    def assert_navigation(self, page, subpage=None, color=True):
        title = ' / '.join(('morph', page) + ((subpage,) if subpage else ()))
        row = next(y for y, line in enumerate(self.screen.display) if line.strip() == title)
        assert row == 1 and self.screen.display[row].startswith('  ' + title), title
        parts = title.split(' / ')
        column = 2
        for index, part in enumerate(parts):
            for x in range(column, column + len(part)):
                cell = self.screen.buffer[row][x]
                assert cell.bg == 'default' and not cell.reverse, (title, x, cell)
                assert cell.underscore == (index < len(parts) - 1), (title, x, cell)
                assert cell.bold == (index == len(parts) - 1), (title, x, cell)
                if not color:
                    assert cell.fg == 'default', (title, x, cell)
            column += len(part) + 3
        assert set(self.screen.display[2].strip()) == {'─'}, self.screen.display
        last_rule = max(y for y, line in enumerate(self.screen.display)
                        if set(line.strip()) == {'─'})
        footer = ' '.join(line.strip() for line in self.screen.display[last_rule + 1:-1])
        assert last_rule > 2 and footer, self.screen.display
        assert not self.screen.display[-1].strip(), self.screen.display

    def click_navigation(self, level):
        row = next(y for y, line in enumerate(self.screen.display)
                   if line.strip().startswith('morph / '))
        parts = self.screen.display[row].strip().split(' / ')
        column = 2 + sum(len(part) + 3 for part in parts[:level])
        self.send(f'\x1b[<0;{column + 1};{row + 1}M'
                  f'\x1b[<0;{column + 1};{row + 1}m')

    def send(self, text):
        if getattr(self, 'fast_recap', False) and text == '\x1b[99;9~':
            os.kill(self.child.pid, signal.SIGUSR2)
        else:
            self.child.send(text)
        self.pump()

    def wait_for_composer(self, timeout=8):
        # Early input can be translated by the startup TTY before Readline
        # installs its raw mode; the permission footer is rendered after that point.
        deadline = time.monotonic() + timeout
        while 'perm: ' not in self.raw:
            assert time.monotonic() < deadline, self.raw[-4000:]
            self.pump(.05)

    def request(self):
        until = time.monotonic() + 8
        while time.monotonic() < until:
            self.pump(0.05)
            try:
                return Model.requests.get_nowait()
            except queue.Empty:
                pass
        raise AssertionError('model request did not arrive\n' + self.raw[-3000:])


def main():
    driver = Path(sys.argv[1]).resolve()
    server = LoopbackHTTPServer(('127.0.0.1', 0), Model)
    server.daemon_threads = True
    threading.Thread(target=server.serve_forever, daemon=True).start()
    with tempfile.TemporaryDirectory(prefix='morph-pty-') as temp:
        terminal = Terminal(driver, Path(temp), server.server_port, hooks_enabled=False)
        releases = []
        try:
            piped = subprocess.run(
                [str(driver), str(Path(temp) / 'config.toml'), temp,
                 str(Path(temp) / 'pipe.db')],
                input='/help\n/quit\n', text=True, capture_output=True,
                env={**os.environ, 'MORPH_PTY_API_KEY': 'local-test'}, timeout=10)
            assert piped.returncode == 0, piped.stderr
            assert '/help' in piped.stdout, piped.stdout
            assert '\x1b' not in piped.stdout, repr(piped.stdout)
            assert 'Ctrl+T transcript' not in piped.stdout, piped.stdout
            assert 'Enter send/adjust' not in piped.stdout, piped.stdout
            with subprocess.Popen(
                    [str(driver), str(Path(temp) / 'config.toml'), temp,
                     str(Path(temp) / 'pipe-model.db')],
                    stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                    text=True, env={**os.environ, 'MORPH_PTY_API_KEY': 'local-test'}) as process:
                process.stdin.write('pipe task\n/quit\n')
                process.stdin.flush()
                try:
                    _, pipe_release = Model.requests.get(timeout=8)
                    pipe_release.delta = {'content': 'PIPE_FINAL_SENTINEL 中文'}
                    pipe_release.set()
                    output, errors = process.communicate(timeout=10)
                    assert process.returncode == 0, errors
                    assert 'PIPE_FINAL_SENTINEL 中文' in output, output
                    assert '\x1b' not in output, repr(output)
                finally:
                    if process.poll() is None:
                        process.kill()
                        process.communicate()
            terminal.pump(1)
            idle = terminal.snapshot('idle')
            rows = idle.splitlines()
            prompt_row = next(i for i, row in enumerate(rows) if '›' in row)
            assert rows[prompt_row].startswith('› '), idle
            assert 'ctx 0 / 128k · 0 cr' in rows[prompt_row + 2], idle
            assert 'morph · pty-test' in rows[prompt_row + 2], idle
            assert terminal.screen.buffer[prompt_row][0].bg == '3a3a3a', idle
            assert rows[prompt_row + 2].rstrip().endswith('? Ctrl+K'), idle
            assert Path(temp).name in rows[2], idle
            assert Path(temp).name[-12:] in rows[prompt_row + 2], idle
            terminal.send('idle 中文 draft')
            terminal.pump(.3)
            before = len(terminal.raw)
            terminal.pump(1.3)
            assert terminal.raw[before:] == '', repr(terminal.raw[before:])
            assert 'idle 中文 draft' in terminal.snapshot('idle draft remains quiet')
            terminal.send('\x15')
            with sqlite3.connect(Path(temp) / 'data.db') as database:
                database.execute("""INSERT INTO scheduled_tasks
                    (title,kind,status,trigger_type,next_run_at,action_type,created_at,updated_at)
                    VALUES ('footer test','reminder','pending','once',4102444800,
                            'reminder',1,1)""")
            terminal.pump(1.2)
            pending = terminal.snapshot('pending task footer refresh')
            assert 'Tasks 0 running · 1 pending' in pending, pending
            assert 'pty-test' in pending and 'ctx ' in pending, pending
            terminal.child.setwinsize(24, 40)
            terminal.screen.resize(lines=24, columns=40)
            terminal.pump(.5)
            narrow_tasks = terminal.snapshot('narrow active task footer')
            assert 'Tasks 0 running · 1 pending' in narrow_tasks, narrow_tasks
            assert 'ctx ' in narrow_tasks, narrow_tasks
            terminal.child.setwinsize(24, 80)
            terminal.screen.resize(lines=24, columns=80)
            terminal.pump(.5)
            with sqlite3.connect(Path(temp) / 'data.db') as database:
                database.execute("UPDATE scheduled_tasks SET status='running', updated_at=?",
                                 (int(time.time()),))
            terminal.pump(1.2)
            running = terminal.snapshot('running task footer refresh')
            assert 'Tasks 1 running · 0 pending' in running, running
            with sqlite3.connect(Path(temp) / 'data.db') as database:
                database.execute("UPDATE scheduled_tasks SET status='completed'")
            terminal.pump(1.2)
            completed_tasks = terminal.snapshot('completed task footer clears')
            assert 'Tasks ' not in completed_tasks, completed_tasks
            terminal.send('preserved task draft')
            with sqlite3.connect(Path(temp) / 'data.db') as database:
                database.execute("""INSERT INTO scheduled_tasks
                    (title,kind,status,trigger_type,next_run_at,action_type,payload_json,
                     created_at,updated_at)
                    VALUES ('DNS notification','reminder','pending','once',1,
                            'reminder',?,1,1)""",
                    (json.dumps({'message': '**DNS check complete**\n\n'
                                 '| Interface | DNS |\n|---|---|\n'
                                 '| en0 | 10.1.0.2 |\n'}),))
            terminal.pump(2)
            notification = terminal.snapshot('task markdown notification preserves draft')
            assert 'DNS check complete' in notification, notification
            assert next(row for row in notification.splitlines()
                        if 'DNS check complete' in row).startswith('├ DNS'), notification
            assert '**' not in notification and '|---|---|' not in notification, notification
            assert '10.1.0.2' in notification and 'inbox #' in notification, notification
            assert 'preserved task draft' in notification, notification
            assert notification.count('[task]') == 1, notification
            terminal.send('\x15')
            terminal.send('\r\r\r')
            empty = terminal.snapshot('repeated empty Enter')
            assert sum(is_empty_composer(row)
                       for row in empty.splitlines()) == 1, empty
            terminal.send('  \r\r\x15')
            terminal.snapshot('whitespace Enter')
            terminal.send('initial task')
            draft = terminal.snapshot('input style before submission')
            draft_row = next(i for i, row in enumerate(draft.splitlines())
                             if row.startswith('› initial task'))
            draft_style = [(terminal.screen.buffer[draft_row][column].fg,
                            terminal.screen.buffer[draft_row][column].bg,
                            terminal.screen.buffer[draft_row][column].bold)
                           for column in range(14)]
            terminal.send('\r')
            starting = terminal.snapshot('immediate turn status')
            assert 'Starting' not in starting and 'Thinking' not in starting, starting
            assert '◉ Working ·' in starting and 'Esc to interrupt' in starting, starting
            starting_rows = starting.splitlines()
            user_row = next(i for i, row in enumerate(starting_rows)
                            if row.startswith('› initial task'))
            assert '\\x0d' not in terminal.raw, terminal.raw[-3000:]
            assert terminal.screen.buffer[user_row][0].fg == '8a8a8a', starting
            assert not terminal.screen.buffer[user_row][0].bold, starting
            assert not terminal.screen.buffer[user_row][2].bold, starting
            assert [(terminal.screen.buffer[user_row][column].fg,
                     terminal.screen.buffer[user_row][column].bg,
                     terminal.screen.buffer[user_row][column].bold)
                    for column in range(14)] == draft_style, starting
            assert terminal.screen.buffer[user_row][2].bg == '3a3a3a', starting
            assert all(terminal.screen.buffer[user_row][column].bg == '3a3a3a'
                       for column in range(terminal.screen.columns)), starting
            for padding_row in (user_row - 1, user_row + 1):
                assert not starting_rows[padding_row].strip(), starting
                assert all(terminal.screen.buffer[padding_row][column].bg == '3a3a3a'
                           for column in range(terminal.screen.columns)), starting
            assert starting_rows[user_row + 1].strip() != '│', starting
            working_row = next(i for i, row in enumerate(starting_rows)
                               if 'Working ·' in row)
            assert starting_rows[working_row].startswith('◉ Working ·'), starting
            assert working_row > 0 and not starting_rows[working_row - 1].strip(), starting
            first, release = terminal.request()
            releases.append(release)
            assert '›' in terminal.snapshot('model running'), 'composer missing'
            feed_frames = [frame for frame, _ in terminal.published_frames
                           if 'Live output' in frame]
            assert feed_frames, 'streaming feed must use synchronized updates'
            for frame in feed_frames:
                assert '› ' in frame and 'ctx ' in frame, repr(frame)
                assert frame.rfind('› ') > frame.rfind('Live output'), repr(frame)
            terminal.pump(0.8)
            tick_start = len(terminal.raw)
            tick_frames = len(terminal.published_frames)
            before_ticks = terminal.snapshot('settled composer before animation')
            terminal.pump(1.1)
            ticks = terminal.raw[tick_start:]
            cyan = r'(?:36|38;5;6)m◉'
            dim = r'\x1b\[(?:0;)?2(?:m\x1b\[|;)' + cyan
            bright = r'\x1b\[0(?:m\x1b\[|;)' + cyan
            assert re.search(dim, ticks), 'running dot must enter its dim phase'
            assert re.search(bright, ticks), 'running dot must enter its bright phase'
            animated = terminal.published_frames[tick_frames:]
            assert len(animated) >= 2, 'waiting status must keep animating'
            for frame, cursor in animated:
                rows = frame.splitlines()
                composer = max(i for i, row in enumerate(rows) if is_empty_composer(row))
                assert cursor == composer, frame
                assert 'ctx ' in frame, frame
                assert frame.count('Live output') == before_ticks.count('Live output'), frame
            assert 'Live output' not in ticks and 'ctx ' not in ticks, repr(ticks)
            terminal.send('改成中文🙂')
            draft = terminal.snapshot('Chinese draft during spinner')
            assert '改成中文🙂' in draft, draft
            terminal.send('\x1b[D\x7f')
            terminal.send('新')
            terminal.send('\x05\r')
            assert 'Messages queued' in terminal.raw, terminal.raw[-3000:]
            assert 'Requirement queued' not in terminal.raw
            queued = [state for state in terminal.queued_states if '└ 改成中新🙂' in state]
            assert queued, 'No rendered queue state was observed'
            for state in queued:
                assert '› 改成中新🙂' not in state, 'Queued input was committed early:\n' + state
                rows = state.splitlines()
                queue_row = next(row for row in rows if '└ 改成中新🙂' in row)
                queue_header = next(row for row in rows if '└ Messages queued' in row)
                working = next(row for row in rows if 'Working ·' in row)
                assert queue_header.index('└') == working.index('Working') == 2, state
                assert queue_row.index('└') == queue_header.index('└') + 2, state
            started = time.monotonic()
            terminal.pump(0.4)
            assert Model.requests.empty(), 'queued input interrupted before Esc'
            terminal.send('draft preserved by Esc')
            terminal.send('\x1b')
            second, release2 = terminal.request()
            releases.append(release2)
            assert time.monotonic() - started < 2.5, 'steering waited for model completion'
            consumed = terminal.snapshot('steering queue consumed')
            assert '\\x0d' not in terminal.raw, terminal.raw[-3000:]
            assert 'Messages queued' not in consumed, consumed
            assert 'draft preserved by Esc' in consumed, consumed
            terminal.send('\x15')
            assert sum('› 改成中新🙂' in row for row in consumed.splitlines()) == 1, consumed
            assert not release.is_set(), 'first request must still be gated'
            user_text = [m['content'] for m in second['messages'] if m['role'] == 'user']
            assert user_text[-1] == '改成中新🙂', user_text
            terminal.send('second adjustment\r')
            terminal.send('\x1b')
            third, release_next = terminal.request()
            releases.append(release_next)
            user_text = [m['content'] for m in third['messages'] if m['role'] == 'user']
            assert user_text[-2:] == ['改成中新🙂', 'second adjustment'], user_text
            release.set()
            release2.set()
            release2 = release_next
            terminal.send('burst one\rburst two\rburst three\rburst four\r')
            terminal.pump(0.3)
            assert Model.requests.empty(), 'burst instructions interrupted before Esc'
            terminal.send('QUEUE_LAYOUT_DRAFT')
            for columns in (120, 80, 60):
                terminal.child.setwinsize(24, columns)
                terminal.screen.resize(24, columns)
                state = terminal.snapshot(f'{columns}: queued messages and overflow align')
                rows = state.splitlines()
                working = next(row for row in rows if 'Working ·' in row)
                queue_header = next(row for row in rows if '└ Messages queued' in row)
                assert queue_header.index('└') == working.index('Working'), state
                detail_column = queue_header.index('└') + 2
                details = [(i, row) for i, row in enumerate(rows)
                           if any(text in row for text in
                                  ('burst one', 'burst two', 'burst three', '+1 more queued'))]
                assert len(details) == 4 and 'burst four' not in state, state
                for index, row in details:
                    assert row.startswith('    └ ') and row.index('└') == detail_column, state
                    assert terminal.screen.buffer[index][detail_column].fg == '8a8a8a', state
                    assert terminal.screen.buffer[index][detail_column].bg == 'default', state
                assert 'QUEUE_LAYOUT_DRAFT' in state, state
                assert not release2.is_set(), 'layout must be checked while the backend is held'
            terminal.send('\x15')
            terminal.send('\x1b')
            burst, burst_release = terminal.request()
            releases.append(burst_release)
            users = [m['content'] for m in burst['messages'] if m['role'] == 'user']
            assert users[-4:] == ['burst one', 'burst two', 'burst three', 'burst four'], users
            assert Model.requests.empty(), 'one Esc must drain the whole burst'
            release2.set()
            release2 = burst_release
            terminal.send('unsent draft 中文')
            draft = terminal.snapshot('draft across model transition')
            assert 'unsent draft 中文' in draft
            assert 'Thinking' not in draft, draft
            terminal.child.setwinsize(24, 40)
            terminal.screen.resize(24, 40)
            terminal.pump(0.5)
            assert 'unsent draft 中文' in terminal.snapshot('narrow resize')
            terminal.send('\x15' + 'long 中文 ' * 10)
            wrapped = terminal.snapshot('wrapped draft')
            wrapped_composer_row = next(i for i, row in enumerate(wrapped.splitlines())
                                        if row.startswith('› long '))
            release2.set()
            terminal.pump(1)
            completed = terminal.snapshot('wrapped draft after completion')
            assert completed.count('long') == 10, completed
            assert completed.count('UPDATED ANSWER') == 1, completed
            assert completed.count('Worked for ') == 1, completed
            completed_rows = completed.splitlines()
            worked_row = next(i for i, row in enumerate(completed_rows)
                              if 'Worked for ' in row)
            assert completed_rows[worked_row].startswith('  Worked for '), completed
            assert worked_row > 0 and not completed_rows[worked_row - 1].strip(), completed
            assert not completed_rows[worked_row + 1].strip(), completed
            assert terminal.screen.buffer[worked_row + 1][0].bg != '3a3a3a', completed
            composer_row = next(i for i, row in enumerate(completed_rows)
                                if row.startswith('› long '))
            assert composer_row == wrapped_composer_row, completed
            assert composer_row > worked_row + 2, completed
            assert terminal.screen.buffer[composer_row - 1][0].bg == '3a3a3a', completed
            for row in range(worked_row + 1, composer_row - 1):
                assert not completed_rows[row].strip(), completed
                assert terminal.screen.buffer[row][0].bg != '3a3a3a', completed
            assert 'Working ·' not in completed, completed
            assert completed.count('ctx ') == 1, completed
            assert 'perm: ask' in completed, completed
            idle_start = len(terminal.published_frames)
            completed_receipt = next(row.strip() for row in completed.splitlines()
                                     if 'Worked for ' in row)
            terminal.pump(2)
            terminal.send('\x1b[O\x1b[I')
            terminal.send('\x15' + 'long 中文 ' * 10)
            idle = terminal.snapshot('completed work remains single during idle refresh')
            assert idle.count('Worked for ') == 1, idle
            for frame, _ in terminal.published_frames[idle_start:]:
                receipts = [row.strip() for row in frame.splitlines() if 'Worked for ' in row]
                assert receipts == [completed_receipt], frame
            idle_rows = idle.splitlines()
            worked_row = next(i for i, row in enumerate(idle_rows) if 'Worked for ' in row)
            idle_composer_row = next(i for i, row in enumerate(idle_rows)
                                     if row.startswith('› long '))
            assert idle_composer_row > worked_row + 2, idle
            assert terminal.screen.buffer[idle_composer_row - 1][0].bg == '3a3a3a', idle
            terminal.send('\x15\r')
            terminal.send('ask a question\r')
            ask_request, ask_release = terminal.request()
            releases.append(ask_release)
            terminal.send('draft before question')
            ask_release.delta = {'tool_calls': [{'index': 0, 'id': 'ask-1',
                'type': 'function', 'function': {'name': 'ask_user',
                'arguments': json.dumps({'question': 'Choose a color', 'choices': ['Blue', 'Red']})}}]}
            ask_release.set()
            terminal.pump(1)
            question = terminal.snapshot('ask_user owns input')
            assert 'Choose a color' in question, question
            terminal.send('1\r')
            answered, answered_release = terminal.request()
            releases.append(answered_release)
            assert any(m['role'] == 'tool' and 'Blue' in m['content'] for m in answered['messages'])
            assert 'draft before question' in terminal.snapshot('draft restored after ask_user')
            answered_release.set()
            terminal.pump(0.5)
            terminal.send('\x15\r')
            terminal.send('cancel this\r')
            third, release3 = terminal.request()
            releases.append(release3)
            terminal.send('\x1b')
            terminal.pump(1.5)
            release3.set()
            terminal.pump(0.5)
            assert '›' in terminal.snapshot('after escape cancellation')
            terminal.send('ctrl-c test\r')
            _, ctrl_release = terminal.request()
            releases.append(ctrl_release)
            terminal.send('draft to cancel')
            terminal.send('\x03')
            terminal.pump(1.2)
            cancelled = terminal.snapshot('after Ctrl-C')
            assert 'Thinking' not in cancelled, cancelled
            ctrl_release.set()
            terminal.send('\x1b[200~pasted 中文\nsecond line\x1b[201~')
            terminal.snapshot('bracketed multiline paste')
            terminal.send('\r')
            pasted, paste_release = terminal.request()
            releases.append(paste_release)
            users = [m['content'] for m in pasted['messages'] if m['role'] == 'user']
            assert users[-1] == 'pasted 中文\nsecond line', users
            terminal.send('line one\x0aline two\x1b\rline three')
            multiline = terminal.snapshot('Ctrl-J and Alt-Enter draft')
            assert all(line in multiline for line in ['line one', 'line two', 'line three']), multiline
            terminal.child.setwinsize(24, 80)
            terminal.screen.resize(24, 80)
            terminal.pump(0.5)
            terminal.snapshot('widen with multiline draft')
            paste_release.set()
            terminal.pump(0.5)
            terminal.send('\x03')
            cleared = terminal.snapshot('Ctrl-C clears multiline draft before exit')
            composer_rows = [row for row in cleared.splitlines() if row.lstrip().startswith('›')]
            assert composer_rows and is_empty_composer(composer_rows[-1]), cleared
            terminal.send('/quit\r')
            terminal.child.expect(pexpect.EOF)
            terminal.child.close()
            assert terminal.child.exitstatus == 0
            assert not terminal.duplicate_prompts, terminal.duplicate_prompts[0]
            print('PASS: live input, prompt interruption, UTF-8 editing, FIFO steering, draft persistence, resize, wrapping, ask_user, Esc, Ctrl-C, multiline paste, exit')
        finally:
            for release in releases:
                release.set()
            terminal.child.close(force=True)
            artifacts = Path(tempfile.gettempdir()) / ('morph-pty-artifacts-' + driver.parents[1].name)
            artifacts.mkdir(exist_ok=True)
            (artifacts / 'transcript.ansi').write_text(terminal.raw)
            (artifacts / 'screens.txt').write_text('\n\n'.join(
                label + '\n' + screen for label, screen in terminal.snapshots))
            server.shutdown()


if __name__ == '__main__':
    main()
