"""MCP overlay remains above late-created session feeds and streaming text."""
from pathlib import Path
import re
import sys
import tempfile
import threading

from loopback_http import LoopbackHTTPServer
from test_cli_mcp_pty import (POPUP_TITLE, assert_popup_background, click_mcp,
                            popup_bounds, visible, wait_for)
from test_cli_pty import Model, Terminal


def popup_cells(terminal):
    top, left, bottom, right = popup_bounds(terminal)
    return tuple(tuple(terminal.screen.buffer[y][x] for x in range(left, right + 1))
                 for y in range(top, bottom + 1))


def check_popup(terminal, color):
    top, left, bottom, right = popup_bounds(terminal)
    assert_popup_background(terminal, left, color, scrollbar=True)
    for y in range(top + 1, bottom):
        assert terminal.screen.buffer[y][left].data == '│', visible(terminal)
        assert terminal.screen.buffer[y][right].data == '│', visible(terminal)
    return top, left, bottom, right


def answer(terminal, label):
    terminal.send('show ' + label + '\r')
    _, release = terminal.request()
    def context_tokens(text):
        footer = next(row for row in text.splitlines() if 'perm: ' in row)
        value = re.search(r'(?:ctx|context) (\d+(?:\.\d+)?)(k?) /', footer)
        assert value, footer
        return float(value[1]) * (1000 if value[2] else 1)
    # The completion receipt can precede the final context statistics. Those
    # statistics can change footer layout, so clicking earlier uses stale cells.
    before = wait_for(terminal, lambda text: context_tokens(text) > 0)
    input_tokens = context_tokens(before)
    release.delta = {'content': '\n\n'.join(
        f'{label} {line}: Small 保留 80 MB 虚拟地址，实际 resident 只有 43。'
        'profile cache allocator。正文覆盖层测试。' for line in range(35))}
    release.set()
    wait_for(terminal, lambda text: 'Worked for' in text and label in text
             and context_tokens(text) > input_tokens)


def run_case(binary, server, width, color):
    with tempfile.TemporaryDirectory(prefix='morph-mcp-overlay-') as temporary:
        directory = Path(temporary)
        config = ''.join(
            f'\n[[mcp.servers]]\nname = "layer-peer-{index}"\n'
            'transport = "stdio"\ncommand = "not-started"\nauto_connect = false\n'
            for index in range(8))
        terminal = Terminal(binary, directory, server.server_port, production=True,
                            hooks_enabled=False, extra_config=config,
                            extra_env={'NO_COLOR': '' if color else '1'})
        terminal.child.setwinsize(30, width)
        terminal.screen.resize(30, width)
        try:
            terminal.wait_for_composer()
            for name in ('layer-first', 'layer-second'):
                terminal.send('/new ' + name + '\r')
                wait_for(terminal, lambda text: 'created and switched' in text)
                answer(terminal, name)
                draft = 'keep-this-input ' + name
                terminal.send(draft)
                before = tuple(terminal.screen.display)
                before_cells = tuple(tuple(terminal.screen.buffer[y][x]
                                           for x in range(width)) for y in range(30))
                cursor = (terminal.screen.cursor.y, terminal.screen.cursor.x)
                click_mcp(terminal)
                top, left, bottom, right = check_popup(terminal, color)
                # Wheel input must hit the overlay, keeping the feed still.
                assert 'layer-peer-0' not in visible(terminal), visible(terminal)
                terminal.send(f'\x1b[<64;{left + 8};{top + 4}M' * 3)
                wait_for(terminal, lambda text: 'layer-peer-0' in text)
                check_popup(terminal, color)
                assert (terminal.screen.cursor.y, terminal.screen.cursor.x) == cursor
                for y in range(30):
                    if top <= y <= bottom:
                        # A wide glyph bisected by the border loses its outer half.
                        for x in range(max(0, left - 1)):
                            assert terminal.screen.buffer[y][x] == before_cells[y][x]
                terminal.send('\x1b')
                wait_for(terminal, lambda text: POPUP_TITLE not in text)
                # Footer progress/hover styling can refresh independently.
                assert tuple(terminal.screen.display[:cursor[0]]) == before[:cursor[0]], visible(terminal)
                assert draft in visible(terminal), visible(terminal)
                assert (terminal.screen.cursor.y, terminal.screen.cursor.x) == cursor
                terminal.send('\x15')

            # An old cached feed and a new feed must share the same layer policy.
            terminal.send('/switch layer-first\r')
            wait_for(terminal, lambda text: 'switched to session: layer-first' in text)
            click_mcp(terminal)
            check_popup(terminal, color)
            terminal.send('\x1b')
            terminal.send('/switch layer-second\r')
            wait_for(terminal, lambda text: 'switched to session: layer-second' in text)
            terminal.send('stream while popup is open\r')
            _, release = terminal.request()
            click_mcp(terminal)
            check_popup(terminal, color)
            panel = popup_cells(terminal)
            release.delta = {'content': '\n\n'.join(
                'STREAMING_UNDERLAY 正文继续更新 allocator profile cache。' for _ in range(35))}
            release.set()
            wait_for(terminal, lambda text: 'STREAMING_UNDERLAY' in text)
            check_popup(terminal, color)
            assert popup_cells(terminal) == panel, visible(terminal)
            terminal.send('\x1b')
            wait_for(terminal, lambda text: POPUP_TITLE not in text and 'Worked for' in text)
            print(f'PASS MCP overlay layers: width={width}, color={color}', flush=True)
        finally:
            artifacts = Path(tempfile.gettempdir()) / f'morph-mcp-overlay-{width}-{color}'
            artifacts.mkdir(exist_ok=True)
            (artifacts / 'screen.txt').write_text(visible(terminal))
            (artifacts / 'raw.vt').write_text(terminal.raw)
            terminal.child.close(force=True)


def main():
    binary = Path(sys.argv[1]).resolve()
    server = LoopbackHTTPServer(('127.0.0.1', 0), Model)
    server.daemon_threads = True
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        for width, color in ((120, True), (80, True), (60, True), (80, False)):
            run_case(binary, server, width, color)
    finally:
        server.shutdown()
        server.server_close()


if __name__ == '__main__':
    main()
