"""Compact command catalogs and MCP details in the retained feed."""
import http.server
from loopback_http import LoopbackHTTPServer
import json
from pathlib import Path
import sys
import tempfile
import threading
import time

from test_cli_pty import Model, Terminal, pexpect, pyte
from test_cli_retained_chat_pty import wait_visible


SERVER_NAME = 'Fixture MCP 中文🙂 with a longer name that wraps across narrow terminals'
FIRST_DESCRIPTION = ('Read the complete original document without changing its contents '
                     'or losing the description when the terminal is resized.')
FIRST_URI = 'fixture://documents/first/' + 'nested-segment-' * 5 + 'end'
SKILL_NAME = 'zzz_lark-workflow-meeting-summary'
SKILL_DESCRIPTION = ('Read complete fixture details, including 中文🙂, without losing '
                     'the description in a narrow terminal.')

SERVER = ('SERVER_NAME = ' + repr(SERVER_NAME) + '\n'
          'FIRST_DESCRIPTION = ' + repr(FIRST_DESCRIPTION) + '\n'
          'FIRST_URI = ' + repr(FIRST_URI) + '\n') + '''import json
import sys

mode = sys.argv[1] if len(sys.argv) > 1 else "ready"
for line in sys.stdin:
    request = json.loads(line)
    if "id" not in request:
        continue
    method = request["method"]
    if ((mode == "initialize-failure" and method == "initialize") or
            (mode == "discovery-failure" and method == "tools/list")):
        print(json.dumps({"jsonrpc": "2.0", "id": request["id"],
                          "error": {"code": -32603, "message": "fixture failed"}}), flush=True)
        continue
    if method == "initialize":
        result = {"protocolVersion": "2025-06-18",
                  "capabilities": {"tools": {}, "resources": {}, "prompts": {}},
                  "serverInfo": {"name": SERVER_NAME, "version": "1.2.3"}}
    elif method == "tools/list":
        result = {"tools": [
            {"name": "echo", "description": "Return the supplied text",
             "inputSchema": {"type": "object"}},
            {"name": "inspect", "description": "Inspect a resource without changing it",
             "inputSchema": {"type": "object"}}]}
    elif method == "resources/list":
        result = {"resources": [
            {"name": "Fixture document", "description": FIRST_DESCRIPTION,
             "uri": FIRST_URI, "mimeType": "text/plain"},
            {"name": "Fixture image", "description": "Read the second document",
             "uri": "fixture://documents/second", "mimeType": "image/png"}]}
    elif method == "prompts/list":
        result = {"prompts": [
            {"name": "explain", "description": "Explain the supplied document"},
            {"name": "summarize", "description": "Summarize the supplied document"}]}
    else:
        result = {}
    print(json.dumps({"jsonrpc": "2.0", "id": request["id"], "result": result}), flush=True)
'''


def assert_catalog(screen, names):
    for name in names:
        assert name in screen, screen
        row = next(row for row in screen.splitlines() if name in row and not row.startswith('/'))
        if not row.startswith(('› ', '> ')):
            assert row.startswith('  '), row
    assert not any(glyph in screen for glyph in ('├', '└', '│')), screen


def compact_report(text):
    return ''.join(character for character in text if character not in ' \t\r\n')


def resize(terminal, columns, expected):
    start = len(terminal.published_frames)
    terminal.child.setwinsize(40, columns)
    terminal.screen.resize(40, columns)
    deadline = time.monotonic() + 8
    while (len(terminal.published_frames) == start
           or 2026 << 5 in terminal.screen.mode):
        assert time.monotonic() < deadline, terminal.raw[-4000:]
        terminal.pump(.05)
    return wait_visible(terminal, expected)


def run_case(binary, model, width, color, production):
    with tempfile.TemporaryDirectory(prefix='morph-command-catalog-') as temp:
        directory = Path(temp)
        skill_directory = directory / 'home' / '.agents' / 'skills' / SKILL_NAME
        skill_directory.mkdir(parents=True)
        (skill_directory / 'SKILL.md').write_text(
            f'---\nname: {SKILL_NAME}\ndescription: {SKILL_DESCRIPTION}\n---\n'
            'Read fixture details when explicitly requested.\n')
        script = directory / 'fixture_mcp.py'
        script.write_text(SERVER)
        config = ('\n[[mcp.servers]]\n'
                  'name = "fixture_tree"\ntransport = "stdio"\n'
                  f'command = {json.dumps(sys.executable)}\n'
                  f'args = {json.dumps([str(script)])}\n'
                  'auto_connect = true\nprotocol_version = "2025-06-18"\n'
                  '\n[[mcp.servers]]\n'
                  'name = "manual_peer"\ntransport = "stdio"\n'
                  'command = "not-started-by-this-test"\nauto_connect = false\n')
        for name, mode in (('init_failure', 'initialize-failure'),
                           ('discovery_failure', 'discovery-failure')):
            config += ('\n[[mcp.servers]]\n'
                       f'name = "{name}"\ntransport = "stdio"\n'
                       f'command = {json.dumps(sys.executable)}\n'
                       f'args = {json.dumps([str(script), mode])}\n'
                       'auto_connect = false\nprotocol_version = "2025-06-18"\n')
        terminal = Terminal(binary, directory, model.server_port, hooks_enabled=False,
                            production=production, extra_config=config,
                            extra_env={'NO_COLOR': '' if color else '1'})
        try:
            terminal.child.setwinsize(40, width)
            terminal.screen = pyte.Screen(width, 40)
            terminal.stream = pyte.Stream(terminal.screen)
            terminal.wait_for_composer()
            wait_visible(terminal, 'MCP 1/4')
            terminal.send('/clear\r/help\r')
            screen = wait_visible(terminal, 'Use /help <command>')
            assert_catalog(screen, ('Use /help <command>',))
            terminal.send('/clear\r/ext list\r')
            screen = wait_visible(terminal, 'inspect')
            assert_catalog(screen, ('echo', 'inspect'))
            for name in ('echo', 'inspect'):
                tool_row = next(row for row in screen.splitlines() if name in row)
                assert tool_row.startswith('  ● '), tool_row
            assert 'enabled ·' not in screen and 'disabled ·' not in screen, screen
            terminal.send('/clear\r/skill list\r')
            screen = wait_visible(terminal, SKILL_NAME)
            assert_catalog(screen, (SKILL_NAME,))
            skill_row = next(row for row in screen.splitlines() if SKILL_NAME in row)
            assert skill_row.startswith('  ◯ '), skill_row
            if width >= 80:
                assert 'Read complete fixture details' in skill_row, screen
            assert 'available ·' not in screen, screen
            alternate_width = 60 if width != 60 else 80
            terminal.send('catalog draft 中文🙂')
            wait_visible(terminal, 'catalog draft 中文🙂')
            resized = resize(terminal, alternate_width, SKILL_NAME)
            assert_catalog(resized, (SKILL_NAME, 'catalog draft 中文🙂'))
            if alternate_width >= 80:
                skill_row = next(row for row in resized.splitlines() if SKILL_NAME in row)
                assert 'Read complete fixture details' in skill_row, resized
            assert 'available ·' not in resized, resized
            resize(terminal, width, SKILL_NAME)
            terminal.send('\x15/clear\r/skill info ' + SKILL_NAME + '\r')
            screen = wait_visible(terminal, 'Description')
            assert_catalog(screen, (SKILL_NAME, 'Directory', 'Description'))
            assert compact_report(SKILL_DESCRIPTION) in compact_report(screen), screen
            for columns in (alternate_width, width):
                resized = resize(terminal, columns, 'Description')
                assert_catalog(resized, (SKILL_NAME, 'Directory', 'Description'))
                assert compact_report(SKILL_DESCRIPTION) in compact_report(resized), resized
                assert compact_report(str(skill_directory)) in compact_report(resized), resized
                rows = resized.splitlines()
                directory_row = next(index for index, row in enumerate(rows) if 'Directory' in row)
                description_row = next(index for index, row in enumerate(rows) if 'Description' in row)
                for row in rows[directory_row + 1:description_row]:
                    if row.strip():
                        assert row.startswith(' ' * 18), resized
            terminal.send('/clear\r/mcp\r')
            screen = wait_visible(terminal, 'Use /mcp info')
            assert 'MCP servers (4)' in screen, screen
            assert_catalog(screen, ('fixture_tree', 'manual_peer'))
            ready = next(row for row in screen.splitlines() if 'fixture_tree' in row)
            manual = next(row for row in screen.splitlines() if 'manual_peer' in row)
            assert ready.startswith('  ● fixture_tree'), ready
            assert manual.startswith('  ◯ manual_peer'), manual
            assert 'ready' in screen and 'disconnected' in screen, screen
            assert 'Capabilities' not in screen and 'Protocol' not in screen, screen
            resized = resize(terminal, alternate_width, 'manual_peer')
            assert_catalog(resized, ('fixture_tree', 'manual_peer'))
            resize(terminal, width, 'manual_peer')
            terminal.send('/clear\r/mcp info fixture_tree\r')
            screen = wait_visible(terminal, 'Capabilities')
            assert_catalog(screen, ('MCP server fixture_tree', 'Protocol'))
            assert compact_report(SERVER_NAME) in compact_report(screen), screen
            assert '2025-06-18' in screen and '1.2.3' in screen, screen
            for capability in ('Tools: yes', 'Resources: yes', 'Prompts: yes'):
                assert compact_report(capability) in compact_report(screen), screen
            resized = resize(terminal, alternate_width, 'Capabilities')
            assert compact_report(SERVER_NAME) in compact_report(resized), resized
            assert '2025-06-18' in resized, resized
            assert_catalog(resized, ('MCP server fixture_tree', 'Capabilities'))
            resize(terminal, width, 'Capabilities')
            for command, heading, names in (
                    ('tools', 'MCP tools', ('echo', 'inspect')),
                    ('resources', 'MCP resources', ('Fixture document', 'Fixture image')),
                    ('prompts', 'MCP prompts', ('explain', 'summarize'))):
                terminal.send('/clear\r/mcp ' + command + ' fixture_tree\r')
                screen = wait_visible(terminal, names[-1])
                assert heading in screen, screen
                assert_catalog(screen, names)
                if command == 'resources':
                    assert FIRST_URI in compact_report(screen), screen
                    assert compact_report(FIRST_DESCRIPTION) in compact_report(screen), screen
                    assert 'fixture://documents/second' in screen, screen
                    resized = resize(terminal, alternate_width, 'Fixture image')
                    assert_catalog(resized, names)
                    assert FIRST_URI in compact_report(resized), resized
                    assert compact_report(FIRST_DESCRIPTION) in compact_report(resized), resized
                    assert 'fixture://documents/second' in resized, resized
                    resize(terminal, width, 'Fixture image')
            for command, result, marker in (
                    ('connect fixture_tree', "MCP server 'fixture_tree' already connected", '●'),
                    ('disconnect fixture_tree', "MCP server 'fixture_tree' disconnected", '●'),
                    ('connect fixture_tree', "MCP server 'fixture_tree' connected", '●'),
                    ('connect fixture_tree', "MCP server 'fixture_tree' already connected", '●'),
                    ('connect manual_peer', "failed to connect to 'manual_peer':", '✖'),
                    ('connect init_failure', "failed to connect to 'init_failure':", '✖'),
                    ('connect discovery_failure', "failed to discover 'discovery_failure':", '✖'),
                    ('disconnect discovery_failure',
                     "MCP server 'discovery_failure' disconnected", '●'),
                    ('connect missing', 'MCP server not found: missing', '✖')):
                terminal.send('/clear\r/mcp ' + command + '\r')
                screen = wait_visible(terminal, result)
                receipt = next(row for row in screen.splitlines() if result in row)
                assert receipt.startswith('  ' + marker), screen
                assert screen.count(result) == 1, screen
                assert 'Connecting' not in screen and 'Discovering capabilities' not in screen
                assert any(row.rstrip() == '/mcp ' + command
                           for row in screen.splitlines()), screen
                assert '› /mcp' not in screen and '> /mcp' not in screen, screen
                assert sum(row.startswith(('› ', '> '))
                           for row in screen.splitlines()) == 1, screen
            terminal.send('/quit\r')
            terminal.child.expect(pexpect.EOF, timeout=8)
            terminal.raw += terminal.child.before
            terminal.child.close()
            assert terminal.child.exitstatus == 0, terminal.raw[-4000:]
            if not color:
                assert '\x1b[48;5;' not in terminal.raw
            print(f'PASS command catalogs: width={width}, color={color}', flush=True)
        finally:
            terminal.child.close(force=True)


def main():
    driver = Path(sys.argv[1]).resolve()
    production = Path(sys.argv[2]).resolve()
    model = LoopbackHTTPServer(('127.0.0.1', 0), Model)
    model.daemon_threads = True
    threading.Thread(target=model.serve_forever, daemon=True).start()
    try:
        run_case(driver, model, 120, True, False)
        run_case(driver, model, 80, True, False)
        run_case(production, model, 60, False, True)
    finally:
        model.shutdown()
        model.server_close()


if __name__ == '__main__':
    main()
