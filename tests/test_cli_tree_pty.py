"""Flat skill catalogs preserve full names and bound CJK descriptions."""
from pathlib import Path
import sys
import tempfile

from test_cli_pty import Terminal
from test_cli_slash_pty import wait_for
from wcwidth import wcswidth
import pyte


def main():
    driver = Path(sys.argv[1]).resolve()
    for width in (40, 80, 120):
        with tempfile.TemporaryDirectory(prefix='morph-tree-pty-') as temp:
            directory = Path(temp)
            for index in range(8):
                name = f'skill-{index}-with-an-extremely-long-component-name'
                skill = directory / 'home' / '.agents' / 'skills' / name
                skill.mkdir(parents=True)
                (skill / 'SKILL.md').write_text(
                    f'---\nname: {name}\ndescription: 中文描述 mixed text ' +
                    'with many additional words ' * 12 + '\n---\nInstructions.\n')
            terminal = Terminal(driver, directory, 1, hooks_enabled=False)
            try:
                terminal.wait_for_composer()
                terminal.child.setwinsize(32, width)
                terminal.screen = pyte.Screen(width, 32)
                terminal.stream = pyte.Stream(terminal.screen)
                terminal.pump(.4)
                terminal.send('/skill list\r')
                wait_for(terminal, lambda: sum(
                    row.lstrip().startswith('◯ skill-')
                    for row in terminal.screen.display) == 8)
                terminal.pump(.15)
                rows = terminal.screen.display
                display = '\n'.join(rows)
                entries = [index for index, row in enumerate(rows)
                           if row.lstrip().startswith('◯ skill-')]
                assert len(entries) == 8, display
                assert not any(row.lstrip().startswith(('├ ', '└ ')) for row in rows), display
                for index, start in enumerate(entries):
                    end = entries[index + 1] if index + 1 < len(entries) else len(rows)
                    entry = ''.join(row.strip() for row in rows[start:end])
                    name = f'skill-{index}-with-an-extremely-long-component-name'
                    assert name in entry and '中文描述' in entry, display
                    assert '…' in entry, entry
                assert all(wcswidth(row) <= width for row in rows), display
                assert sum(row.startswith('› ') for row in rows) == 1, display
                if not any('Skills ' in row for row in rows):
                    terminal.send('\x1b[5~')
                    wait_for(terminal, lambda: any('Skills ' in row
                                                 for row in terminal.screen.display))
                print(f'PASS: {width}-column skill catalog preserves eight complete names')
            finally:
                terminal.child.close(force=True)


if __name__ == '__main__':
    main()
