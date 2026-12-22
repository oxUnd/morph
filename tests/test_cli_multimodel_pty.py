"""Configured model choices in the real CLI, including a held Chat request."""
from pathlib import Path
import sys
import tempfile
import threading
import time
import queue
from loopback_http import LoopbackHTTPServer
from test_cli_pty import Model, Terminal, pexpect, pyte
from test_cli_transcript_pty import AlternateScreen
from test_cli_shortcuts_pty import shortcut


class RecordingModel(Model):
    def do_POST(self):
        self.server.seen.put(self.headers.get('Authorization'))
        super().do_POST()


def visible(terminal):
    return '\n'.join(terminal.screen.display)


def wait(terminal, text, timeout=6):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        terminal.pump(.025)
        if text in visible(terminal) and 2026 << 5 not in terminal.screen.mode:
            return visible(terminal)
        assert terminal.child.isalive(), terminal.raw[-4000:]
    raise AssertionError(text + '\n' + visible(terminal))


def run(binary, base, alternate, width, color, reports=None):
    with tempfile.TemporaryDirectory(prefix='morph-model-choices-') as temporary:
        root = Path(temporary)
        additional = [f'choice_{number}' for number in range(7)]
        aliases = ['fast', 'normal', 'default', 'shared'] + additional
        more = ''.join(f"[model.text.{alias}]\nmodel='upstream-{alias}'\n"
                       for alias in additional)
        options = f'''models={aliases}
{more}
[model.text.shared]
model='pty-test'
[model.text.fast]
provider='deepseek'
adapter='deepseek'
model='org/chat.v2:preview'
api_base='http://127.0.0.1:{alternate.server_port}/v1'
api_key_env='MORPH_PTY_ALTERNATE_KEY'
context_limit=64000
[model.text.normal]
model='normal-upstream'
[model.text.default]
model='default-alias-upstream'
[model.image]
models=['fast']
[model.image.fast]
model='image-selected'
[model.video]
models=['fast']
[model.video.fast]
model='video-selected'
[model.audio]
provider='volcengine'
models=['fast']
[model.audio.fast]
model='audio-selected'
'''
        terminal = Terminal(binary, root, base.server_port, production=True,
                            hooks_enabled=False, extra_config=options,
                            extra_env={'MORPH_PTY_ALTERNATE_KEY': 'alternate-local-test',
                                       'NO_COLOR': '' if color else '1'},
                            extra_arguments=() if color else ('--no-color',))
        terminal.child.setwinsize(32, width)
        terminal.screen = AlternateScreen(width, 32)
        terminal.stream = pyte.Stream(terminal.screen)
        held = None
        try:
            terminal.wait_for_composer()
            terminal.send('/model\r')
            frame = wait(terminal, '1/12')
            heading = next(i for i, row in enumerate(terminal.screen.display)
                           if 'Models' in row and '1/12' in row)
            tabs = terminal.screen.display[heading]
            assert all(label in tabs for label in ('Text', 'Image', 'Video', 'Audio', 'Mode')), tabs
            assert 'Change model type' not in frame and 'Collaboration mode...' not in frame, frame
            assert 'pty-test  (default)' in frame and 'pty-test  [shared]' in frame, frame
            assert 'org/chat.v2:preview' in frame and 'fast  -' not in frame, frame
            assert 'upstream-choice_6' not in frame, frame
            assert 'Current' in next(row for row in frame.splitlines() if row.startswith('> ')), frame
            if color:
                active = terminal.screen.buffer[heading][tabs.index('Text')]
                assert active.bold and active.fg != 'default', (active, frame)
            else:
                assert '[Text]' in tabs, tabs

            if reports:
                (reports / f'text-picker-{width}.txt').write_text(frame)
            terminal.send('\x1b[B')
            frame = wait(terminal, 'Alias: fast')
            assert '> org/chat.v2:preview' in frame and 'Provider: deepseek' in frame, frame
            assert 'Current' in next(row for row in frame.splitlines() if '(default)' in row), frame
            shortcut(terminal, 'Next tab', 'Right', 'Next tab')
            shortcut(terminal, 'Previous tab', 'Left', 'Previous tab')
            terminal.send('\x1b[A\x1b[A')
            frame = wait(terminal, '12/12')
            assert '> upstream-choice_6' in frame and 'Alias: choice_6' in frame, frame
            terminal.send('\x1b[C')
            frame = wait(terminal, 'image-selected')
            assert 'Alias: choice_6' not in frame and '12/12' not in frame, frame
            terminal.send('\x1b[C')
            wait(terminal, 'video-selected')
            terminal.send('\x1b[C')
            wait(terminal, 'audio-selected')
            terminal.send('\x1b')
            wait(terminal, 'perm: ask')
            terminal.send('/model\r')
            wait(terminal, '1/12')
            terminal.send('\x1b[D')
            frame = wait(terminal, 'Delegate only')
            assert '> Normal' in frame and 'Ultra' in frame, frame
            terminal.send('\x1b[C')
            frame = wait(terminal, '1/12')
            assert 'Delegate only' not in frame, frame
            terminal.send('\x1b[D\x1b[B\r')
            wait(terminal, 'model mode: ultra')
            terminal.send('/model normal\r')
            wait(terminal, 'model mode: normal')
            terminal.send('/model image\r')
            frame = wait(terminal, 'image-selected')
            assert 'Reference limits' in frame and 'mask: ' in frame, frame
            if reports:
                (reports / f'image-picker-{width}.txt').write_text(frame)
            terminal.send('\x1b[B\r')
            wait(terminal, 'image model selected: fast')
            terminal.send('/model image\r')
            frame = wait(terminal, '> image-selected')
            assert 'Current' in next(row for row in frame.splitlines() if '> image-selected' in row)
            terminal.send('\x1b[D\x1b[B\r')
            wait(terminal, 'text model selected: fast')
            terminal.send('/model video fast\r')
            wait(terminal, 'video-selected')
            terminal.send('/model audio fast\r')
            wait(terminal, 'audio-selected')
            terminal.send('/model text missing-key\r')
            wait(terminal, 'model change failed:')
            # The CLI is launched outside its workspace. Both paths must
            # resolve against -w and travel with the next Chat request.
            (root / 'voice.wav').write_bytes(b'RIFF' + bytes(80))
            (root / 'motion.mp4').write_bytes(b'clip')
            terminal.send('/attach voice.wav\r')
            wait(terminal, '[AUDIO#1]')
            terminal.send('/attach motion.mp4\r')
            wait(terminal, '[VIDEO#1]')
            terminal.send('ALIAS_REQUEST_PROOF\r')
            body, held = terminal.request()
            assert body['model'] == 'org/chat.v2:preview', body
            prompt = next(m['content'] for m in reversed(body['messages']) if m['role'] == 'user')
            assert f'[Audio: {root.resolve()}/voice.wav]' in prompt, prompt
            assert f'[Video: {root.resolve()}/motion.mp4]' in prompt, prompt
            assert alternate.seen.get(timeout=1) == 'Bearer alternate-local-test'
            assert base.seen.empty(), 'Alias request used the default connection'
            terminal.send('/model status\r')
            wait(terminal, 'org/chat.v2:preview')
            terminal.send('DRAFT_WHILE_MODEL_HELD')
            wait(terminal, 'DRAFT_WHILE_MODEL_HELD')
            if reports:
                (reports / f'held-model-request-{width}.txt').write_text(visible(terminal))
            assert not held.is_set(), 'Backend released before editing was verified'
            terminal.send('\x15/model text --default\r')
            wait(terminal, 'wait for the active turn')
            assert not held.is_set()
            held.delta = {'content': 'ALIAS_PROOF_DONE'}
            held.set()
            wait(terminal, 'ALIAS_PROOF_DONE')
            terminal.send('\x15/model text fast\r')
            wait(terminal, 'model switched to: fast')
            terminal.send('\x15/model text --default\r')
            wait(terminal, 'model switched to: Configured default')
            terminal.send('/model text default\r')
            wait(terminal, 'default-alias-upstream')
            terminal.send('/model text normal\r')
            wait(terminal, 'normal-upstream')
            terminal.send('/model list text\r')
            wait(terminal, 'text/fast')
            assert 'alternate-local-test' not in terminal.raw
            assert f'127.0.0.1:{alternate.server_port}' not in terminal.raw
            terminal.send('/quit\r')
            terminal.child.expect(pexpect.EOF, timeout=8)
            terminal.child.close()
            assert terminal.child.exitstatus == 0
            print(f'PASS CLI configured models: width={width}, color={color}', flush=True)
        finally:
            if held:
                held.set()
            terminal.child.close(force=True)


def main():
    binary = Path(sys.argv[1]).resolve()
    reports = Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else None
    if reports:
        reports.mkdir(parents=True, exist_ok=True)
    base = LoopbackHTTPServer(('127.0.0.1', 0), RecordingModel)
    alternate = LoopbackHTTPServer(('127.0.0.1', 0), RecordingModel)
    for server in [base, alternate]:
        server.seen = queue.Queue()
        server.daemon_threads = True
        threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        for width, color in [(120, True), (80, True), (60, False)]:
            run(binary, base, alternate, width, color, reports)
    finally:
        for server in [base, alternate]:
            server.shutdown()
            server.server_close()


if __name__ == '__main__':
    main()
