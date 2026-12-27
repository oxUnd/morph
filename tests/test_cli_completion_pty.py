"""Completion must preserve the bottom composer and its editable draft."""
from loopback_http import LoopbackHTTPServer
from pathlib import Path
import re
import sys
import tempfile
import threading
import time

from test_cli_pty import Model, Terminal, http, pexpect, pyte


def footer_row(terminal):
    # Branding is optional at narrow widths; permission and usage identify the footer.
    rows = [index for index, row in enumerate(terminal.screen.display)
            if 'perm: ' in row and ('ctx ' in row or 'context ' in row)]
    assert len(rows) == 1, '\n'.join(terminal.screen.display)
    return rows[0]


def scenario(driver, server, height, width, wrapped):
    with tempfile.TemporaryDirectory(prefix='morph-completion-pty-') as temp:
        skill = Path(temp) / '.agents/skills/probe-skill'
        (skill / 'agents').mkdir(parents=True)
        (skill / 'SKILL.md').write_text(
            '---\nname: probe-skill\ndescription: Hidden probe\n---\nPROBE_SKILL_BODY\n')
        (skill / 'agents/morph.yaml').write_text('policy:\n  allow_implicit_invocation: false\n')
        alternate = skill.with_name('probe-alt')
        alternate.mkdir()
        (alternate / 'SKILL.md').write_text(
            '---\nname: probe-alt\ndescription: Alternate probe with a long description for narrow terminals\n---\nAlternate body\n')
        terminal = Terminal(driver, Path(temp), server.server_port, hooks_enabled=False)
        release = None
        try:
            terminal.child.setwinsize(height, width)
            terminal.screen = pyte.Screen(width, height)
            terminal.stream = pyte.Stream(terminal.screen)
            terminal.wait_for_composer()
            draft_row = terminal.screen.cursor.y
            terminal.send('probe $')
            assert terminal.screen.cursor.y == draft_row, terminal.screen.display
            terminal.send('pro')
            frame = '\n'.join(terminal.screen.display)
            assert terminal.screen.cursor.y == draft_row, frame
            assert 'Esc close' in terminal.screen.display[draft_row - 1], frame
            first, second = terminal.screen.display[draft_row - 3:draft_row - 1]
            if width <= 60:
                assert first.endswith('…'), frame
            assert first.index('Alternate') == second.index('Hidden'), frame
            assert '> $probe-alt' in frame and 'Hidden probe' in frame, frame
            terminal.send('\x1b')
            terminal.pump(.15)
            frame = '\n'.join(terminal.screen.display)
            assert terminal.screen.cursor.y == draft_row, frame
            assert 'probe $pro' in frame and '$probe-alt' not in frame, frame
            terminal.send('be-')
            terminal.send('\x1b[B')
            assert '> $probe-skill' in '\n'.join(terminal.screen.display), terminal.screen.display
            terminal.send('\r' if width == 80 else '\t')
            assert 'probe $probe-skill' in '\n'.join(terminal.screen.display), terminal.screen.display
            terminal.send('completion layout probe\r')
            body, release = terminal.request()
            assert 'PROBE_SKILL_BODY' in str(body) and 'Hidden probe' not in str(body)
            terminal.pump(0.7)
            draft = '' if wrapped is None else 'draft 中文🙂 ' + (
                'wrapped draft ' * 7 if wrapped else 'kept')
            terminal.send(draft)
            terminal.send('\x1b[D' * 3)
            cursor_column = terminal.screen.cursor.x
            cursor_distance = footer_row(terminal) - terminal.screen.cursor.y
            release.delta = {'content': 'FINAL_LAYOUT_MARKER\n' + '\n'.join(
                f'Answer line {index}' for index in range(height * 2))}
            release.set()
            deadline = time.monotonic() + 5
            while time.monotonic() < deadline:
                terminal.pump(0.05)
                if 'Worked for ' in '\n'.join(terminal.screen.display):
                    break
            terminal.pump(0.3)
            display = '\n'.join(terminal.screen.display)
            assert 'Worked for ' in display, display
            assert footer_row(terminal) == height - 1, display
            assert terminal.screen.cursor.x == cursor_column, display
            assert footer_row(terminal) - terminal.screen.cursor.y == cursor_distance, display
            assert sum(row.startswith('› ') for row in terminal.screen.display[1:]) == 1, display
            # Inspect each synchronized commit, not just the settled screen.
            replay = pyte.Screen(width, height)
            replay_stream = pyte.Stream(replay)
            completed_frames = 0
            for frame in re.split(r'(?<=\x1b\[\?2026l)', terminal.raw):
                replay_stream.feed(frame)
                if 'Worked for ' not in '\n'.join(replay.display):
                    continue
                completed_frames += 1
                footer = [index for index, row in enumerate(replay.display)
                          if 'perm: ' in row and ('ctx ' in row or 'context ' in row)]
                assert footer == [height - 1], '\n'.join(replay.display)
                assert sum(row.startswith('› ') for row in replay.display[1:]) == 1
            assert completed_frames, 'No completed layout commit was captured'
            # The finished layout must stay put on footer polls and the next edit.
            position = (terminal.screen.cursor.x, terminal.screen.cursor.y)
            terminal.pump(1.1)
            assert (terminal.screen.cursor.x, terminal.screen.cursor.y) == position
            terminal.send('X')
            assert footer_row(terminal) == height - 1, '\n'.join(terminal.screen.display)
            terminal.send('\x05\x15/quit\r')
            terminal.child.expect_exact(pexpect.EOF)
            print(f'PASS: completion keeps composer at bottom: {height}x{width}, wrapped={wrapped}')
        finally:
            if release:
                release.set()
            terminal.child.close(force=True)


def main():
    driver = Path(sys.argv[1]).resolve()
    server = LoopbackHTTPServer(('127.0.0.1', 0), Model)
    server.daemon_threads = True
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        for height, width, wrapped in [(24, 60, None), (24, 80, None), (24, 120, False), (18, 40, True)]:
            scenario(driver, server, height, width, wrapped)
    finally:
        server.shutdown()
        server.server_close()


if __name__ == '__main__':
    main()
