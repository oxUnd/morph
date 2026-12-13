"""Local commands must not become chat bubbles or stale composer backgrounds."""
from loopback_http import LoopbackHTTPServer
from pathlib import Path
import sys
import tempfile
import threading
import time

from test_cli_pty import Model, Terminal, http, pexpect
from test_cli_transcript_pty import AlternateScreen
from cli_inline_test_support import is_empty_composer
import pyte


def wait_for(terminal, predicate):
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        terminal.pump(0.05)
        if predicate():
            return
        if not terminal.child.isalive():
            break
    raise AssertionError(f'alive={terminal.child.isalive()} exit={terminal.child.exitstatus} '
                         f'signal={terminal.child.signalstatus}\n' + terminal.raw[-3000:] + '\n' +
                         '\n'.join(terminal.screen.display))


def editor_input(terminal, expected=''):
    rows = terminal.screen.display
    prompts = [index for index, row in enumerate(rows) if row.startswith('› ')]
    assert prompts, '\n'.join(rows)
    row = prompts[-1]
    input_text = rows[row][2:].split('Ctrl+T transcript', 1)[0].rstrip()
    assert (is_empty_composer(rows[row]) if expected == '' else input_text == expected), '\n'.join(rows)
    return row


def composer(terminal, expected=''):
    rows = terminal.screen.display
    row = editor_input(terminal, expected)
    assert row == terminal.screen.lines - 3, '\n'.join(rows)
    # Row zero can contain the pinned question on the same gray surface.
    # The conversation below it must not retain another editable input box.
    backgrounds = [index for index in range(1, terminal.screen.lines)
                   if terminal.screen.buffer[index][0].bg == '3a3a3a']
    assert backgrounds == [row - 1, row, row + 1], (backgrounds, '\n'.join(rows))
    return row


def result_gap(terminal, result, draft=''):
    rows = terminal.screen.display
    prompt_row = composer(terminal, draft)
    output_row = max(index for index, row in enumerate(rows)
                     if (row.strip() == result if result.startswith('/') else result in row))
    if not rows[output_row].startswith('/'):
        assert rows[output_row].startswith('  '), '\n'.join(rows)
        heading = max(index for index, row in enumerate(rows[:output_row])
                      if row.startswith('/'))
        assert output_row == heading + 2, '\n'.join(rows)
        assert not rows[heading + 1].strip(), '\n'.join(rows)
    assert prompt_row == terminal.screen.lines - 3, '\n'.join(rows)
    assert prompt_row - output_row >= 3, '\n'.join(rows)
    if result == 'mode: normal':
        # Status now includes the four modality bindings after its summary.
        output_row = max(i for i in range(output_row, prompt_row - 1) if rows[i].strip())
    gap = output_row + 1
    assert not rows[gap].strip(), '\n'.join(rows)
    assert all(terminal.screen.buffer[gap][column].bg != '3a3a3a'
               for column in range(terminal.screen.columns)), '\n'.join(rows)
    assert all(not rows[y].strip() and
               all(terminal.screen.buffer[y][x].bg == 'default'
                   for x in range(terminal.screen.columns))
               for y in range(gap, prompt_row - 1)), '\n'.join(rows)


def command_heading(terminal, command):
    rows = terminal.screen.display
    matches = [i for i, row in enumerate(rows) if row.rstrip() == command]
    assert matches, '\n'.join(rows)
    row = matches[-1]
    assert terminal.screen.buffer[row][0].fg == 'af87ff', rows[row]
    assert all(terminal.screen.buffer[row][column].bg != '3a3a3a'
               for column in range(terminal.screen.columns)), '\n'.join(rows)
    return row


def main():
    driver = Path(sys.argv[1]).resolve()
    server = LoopbackHTTPServer(('127.0.0.1', 0), Model)
    server.daemon_threads = True
    threading.Thread(target=server.serve_forever, daemon=True).start()
    release = None
    with tempfile.TemporaryDirectory(prefix='morph-slash-pty-') as temp:
        terminal = Terminal(driver, Path(temp), server.server_port, hooks_enabled=False)
        terminal.child.setwinsize(32, 100)
        terminal.screen = AlternateScreen(100, 32)
        terminal.stream = pyte.Stream(terminal.screen)
        try:
            wait_for(terminal, lambda: any(row.startswith('› ')
                                          for row in terminal.screen.display))
            composer(terminal)
            terminal.send('/new slash-rules\r')
            wait_for(terminal, lambda: 'created and switched to session: slash-rules' in
                     '\n'.join(terminal.screen.display))
            result_gap(terminal, 'created and switched to session: slash-rules')
            for command, title in [('/hooks', 'Lifecycle hooks'),
                                   ('/resume', 'Resume a session'),
                                   ('/history', 'history'), ('/hi', 'history'),
                                   ('/jobs', 'morph / jobs'), ('/model mode', 'Select Model Mode'),
                                   ('/m mode', 'Select Model Mode')]:
                terminal.send(command + '\r')
                wait_for(terminal, lambda: title in '\n'.join(terminal.screen.display))
                terminal.send('\x1b')
                composer(terminal)
                command_heading(terminal, command)
                result_gap(terminal, command)
                print(f'PASS: {command} cancellation preserves its plain command heading')
            terminal.send('/model status\r')
            display = '\n'.join(terminal.screen.display)
            assert 'current model: pty-test' in display, display
            composer(terminal)
            heading_row = command_heading(terminal, '/model status')
            output_row = next(index for index, row in enumerate(terminal.screen.display)
                              if 'current model: pty-test' in row)
            assert output_row == heading_row + 2, '\n'.join(terminal.screen.display)
            assert terminal.screen.buffer[output_row][0].bg != '3a3a3a'
            result_gap(terminal, 'mode: normal')
            terminal.send('/rename slash-renamed\r')
            assert 'session renamed to: slash-renamed' in '\n'.join(terminal.screen.display)
            composer(terminal)
            command_heading(terminal, '/rename slash-renamed')
            result_gap(terminal, 'session renamed to: slash-renamed')
            terminal.send('/new gap-probe\r')
            result_gap(terminal, 'created and switched to session: gap-probe')
            terminal.send('/s ^1\r')
            result_gap(terminal, 'switched to session: slash-renamed')
            command_heading(terminal, '/s ^1')
            rows = terminal.screen.display
            heading = command_heading(terminal, '/s ^1')
            previous = max(i for i, row in enumerate(rows)
                           if row.rstrip() == '/new gap-probe')
            assert heading == previous + 2, '\n'.join(rows)
            assert not any('created and switched to session: gap-probe' in row
                           for row in rows), '\n'.join(rows)
            for columns in (120, 80, 60):
                terminal.child.setwinsize(32, columns)
                terminal.screen.resize(lines=32, columns=columns)
                terminal.pump(.2)
                for command in ('/exts', '/model-unknown'):
                    terminal.send(command + '\r')
                    result_gap(terminal, 'unknown command: ' + command)
                    terminal.send('\x1b[A')
                    composer(terminal, command)
                    terminal.send('\x15')
            terminal.child.setwinsize(32, 100)
            terminal.screen.resize(lines=32, columns=100)
            terminal.pump(.2)
            terminal.send('/model status\r')
            composer(terminal)
            terminal.send('\x1b[A')
            composer(terminal, '/model status')
            terminal.send('\x15')
            for command in ('/help /share', '/credits', '/permissions status',
                            '/tasks', '/memory show'):
                terminal.send(command + '\r')
                rows = terminal.screen.display
                heading = command_heading(terminal, command)
                first_result = next(i for i in range(heading + 1, len(rows))
                                    if rows[i].strip())
                assert first_result == heading + 2, '\n'.join(rows)
                composer(terminal)
            preview = Path(temp) / 'preview.md'
            preview.write_text('MARKDOWN_GAP_PROBE\n')
            terminal.send(f'/render {preview}\r')
            rows = terminal.screen.display
            heading = command_heading(terminal, f'/render {preview}')
            result = next(i for i, row in enumerate(rows) if 'MARKDOWN_GAP_PROBE' in row)
            assert result == heading + 2, '\n'.join(rows)
            assert Model.requests.empty(), 'local commands reached the model'
            print('PASS: results, receipts, unknown-command clearing, and Readline recall')
            terminal.send('live probe\r')
            _, release = terminal.request()
            terminal.send('/hooks\r')
            assert 'wait for the active turn' in '\n'.join(terminal.screen.display)
            editor_input(terminal, '/hooks')
            assert Model.requests.empty(), 'local command became model steering'
            terminal.send('\x15/model-unknown\r')
            assert 'unknown command: /model-unknown' in '\n'.join(terminal.screen.display)
            editor_input(terminal)
            assert Model.requests.empty(), 'unknown command reached the model'
            release.delta = {'content': '\n'.join(f'Answer {index}' for index in range(64))}
            release.set()
            terminal.pump(1)
            composer(terminal)
            terminal.send('\x1b[A')
            composer(terminal, '/model-unknown')
            terminal.send('\x15')
            for columns in (120, 80, 60):
                terminal.child.setwinsize(32, columns)
                terminal.screen.resize(lines=32, columns=columns)
                terminal.pump(.2)
                terminal.send(f'Finish a turn before a command at {columns}\r')
                _, release = terminal.request()
                marker = f'COMPLETED_ANSWER_{columns}'
                release.delta = {'content': '\n'.join(
                    [f'Completed line {index}' for index in range(40)] + [marker])}
                release.set()
                wait_for(terminal, lambda: marker in '\n'.join(terminal.screen.display)
                         and 'Working ·' not in '\n'.join(terminal.screen.display))
                terminal.send('/model status\r')
                heading = command_heading(terminal, '/model status')
                rows = terminal.screen.display
                duration = max(i for i, row in enumerate(rows[:heading])
                               if 'Worked for' in row)
                assert heading == duration + 2, '\n'.join(rows)
                assert not rows[heading - 1].strip(), '\n'.join(rows)
                result_gap(terminal, 'mode: normal')
            terminal.send('/quit\r')
            terminal.child.expect_exact(pexpect.EOF)
            print('PASS: busy commands stay local; only known deferred commands retain input')
        finally:
            if release:
                release.set()
            terminal.child.close(force=True)
    server.shutdown()
    server.server_close()


if __name__ == '__main__':
    main()
