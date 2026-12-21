# morph

![demo](misc/demo.png)

A terminal-native multimodal AI agent written in C, with an optional Web interface.

[中文文档](docs/README.md) · [User manual](docs/morph.txt) · [Configuration example](config.toml.example)

**[Install with an AI agent · 让 Agent 帮你安装](INSTALL.md)**

Open the guide on the branch you want and send its URL to Codex or another
terminal agent. Choose CLI, Web, or both when prompted.

## Features

- Text chat, image understanding and editing, and video generation
- File and media tools, managed shell commands, and configurable permissions
- Skills, MCP servers, native extensions, and dynamic JavaScript tools
- Multiple sessions, memory, checkpoints, scheduled tasks, and subagents
- Local SQLite storage, with optional PostgreSQL support
- FastCGI Web console with streaming conversations, uploads, image crops, video clips, and frame selection

## Build

Requires CMake ≥ 3.20, GCC or Clang with C11/C++17 and scope-cleanup support,
plus pkg-config and development packages for SQLite3, libcurl ≥ 7.85 with
asynchronous DNS, libuv ≥ 1.44, GNU Readline ≥ 8, zlib, libffi, libwebp, libxml2,
FreeType, HarfBuzz, libvips, Cairo and PangoCairo.

On macOS:

```sh
brew install cmake pkgconf sqlite curl libuv readline zlib libffi webp libxml2 \
  freetype harfbuzz vips cairo pango
```

From the repository root:

```sh
git clone https://github.com/oxUnd/mathjax-c vendor/mathjax-c
cmake -S . -B build
cmake --build build
```

CMake fetches the remaining dependencies at pinned revisions. To install:

```sh
cmake --install build --prefix /usr/local
```

| Option | Purpose |
| --- | --- |
| `-DBUILD_FASTCGI=ON` | Build the Web backend with libfcgi and libuv ≥ 1.44 |
| `-DENABLE_POSTGRESQL=ON` | Enable PostgreSQL; requires libpq |
| `-DENABLE_ASAN=ON` | Enable AddressSanitizer and UndefinedBehaviorSanitizer |

See [FastCGI deployment](src/sapi/fastcgi/README.md) for Web setup and video-clipping dependencies,
and [Windows builds](docs/windows-cygwin.md) for Cygwin instructions.

### Tests

Tests are enabled by default. Python 3 is needed for convention and integration
checks; PTY tests also require `pexpect` and `pyte`:

```sh
python3 -m venv /tmp/morph-test-venv
/tmp/morph-test-venv/bin/pip install pexpect pyte
cmake -S . -B build -DPython3_EXECUTABLE=/tmp/morph-test-venv/bin/python
cmake --build build
ctest --test-dir build --output-on-failure
```

FastCGI API tests also require ffmpeg and ffprobe. The [local media mock](scripts/mock-server/README.md)
exercises image generation, simulated vision checks and video generation through
the real agent tools without provider charges. See
[concurrency checks](docs/concurrency-checks.md) for sanitizer and diagnostic runs.

## Configuration

Run the setup wizard, then start Morph:

```sh
./build/bin/morph setup
./build/bin/morph
```

The default configuration is `~/.morph/config.toml`. Use `-c <path>` to select
another file. Reference credentials through `api_key_env` and set those variables
before launch. Text, vision, image, video and optional audio models are configured
independently. Set `[model.audio]` to enable Seed Audio 1.5 generation through
`audio_gen`; see the commented audio example in `config.toml.example`.

See [setup](docs/setup.md), [model defaults](docs/setup-model-defaults.md), and the
[configuration reference](skills/morph-usage/references/configuration.md).

### PostgreSQL storage

Build with `-DENABLE_POSTGRESQL=ON`, then configure `[database]` in the selected
TOML file. See [storage configuration](skills/morph-usage/references/configuration.md#storage-and-memory-budgets)
for connection, TLS and deployment requirements.

## Usage

```sh
morph                              # interactive chat after installation
morph -w /path/to/project           # choose a workspace
morph -p "Explain this repository"  # run one prompt and exit
morph resume                       # browse saved sessions
morph resume <name-or-id>           # continue a session
```

In chat, `/permissions` selects an access mode, `/rewind` restores a checkpoint,
and `/memory` opens saved memory. Enter queues additional instructions during a
turn; Ctrl+C cancels it. See the [user manual](docs/morph.txt) for all commands.

## macOS launcher

Build Morph.app with Swift from Xcode Command Line Tools and Python ≥ 3.11.
The launcher opens terminal sessions in Kitty, iTerm2 or Ghostty. Omit `--binary build/bin/morph`
to build the launcher without a local CLI binary.

```sh
python3 scripts/create-macos-app.py --binary build/bin/morph --output ~/Applications/Morph.app
open ~/Applications/Morph.app
```

Choose the terminal configuration and workspace in the launcher. **API Keys**
combines the selected configuration and `~/.morph/web/config.toml` in one
Keychain form. Shared variable names need one entry. **Updates…** checks
Homebrew versions for both `morph` and `morph-fastcgi`. See the
[manual](docs/morph.txt) for signing options.

Quick Setup offers **Install Morph & Web…** on a fresh Mac or **Install Web…**
if the CLI is already available. Finish in Terminal and click **Check Again**.
For a terminal-only setup, choose **Skip Web**. **Set Up Web…** brings it back.
Click **Start Web** in the same window, then **Open Web**. Hover over or click
the status symbol for ports, process IDs, **View Log** and **Stop Web**.
The panel shows the Web configuration path. **Edit Config…** opens that
file while keeping your terminal configuration selected.
The service tries free local ports automatically. See the
[Web manual](docs/morph-fastcgi.txt) for Homebrew trust and configuration.

## Windows

Supports Windows 10 version 2004 or later and Windows 11, x64. Extract the ZIP
from [Releases](https://github.com/oxUnd/morph/releases/latest); the Cygwin runtime
is included. Use Windows Terminal ≥ 1.22 for native image previews:

```powershell
.\morph.cmd setup
.\morph.cmd
```

## Documentation

| Topic | Guide |
| --- | --- |
| Sessions, history and sharing | [History](docs/cli-history.md), [sharing](docs/cli-share.md) |
| Skills and MCP | [Management commands](docs/cli-management.md), [MCP setup](docs/setup-mcp.md) |
| Permissions and sandbox | [Permissions](docs/permissions-design.md), [sandbox](docs/sandbox.md) |
| Memory and automation | [Memory](docs/memory.md), [scheduled tasks](docs/scheduled-tasks.md), [hooks](docs/hooks.md) |
| Checkpoints and collaboration | [Checkpoints](docs/checkpointing.md), [subagents](docs/multi-agent.md) |
| Extensions and dynamic tools | [Extensions](docs/extension-development.md), [QuickJS tools](docs/quickjs-tools.md) |
| Web interface | [FastCGI/Web manual](docs/morph-fastcgi.txt), [design system](docs/web-design-system.md), [deployment and API](src/sapi/fastcgi/README.md) |
| Development | [Agent guide](AGENTS.md), [runtime architecture](docs/runtime-architecture.md) |

See the [documentation index](docs/README.md) for all guides.
