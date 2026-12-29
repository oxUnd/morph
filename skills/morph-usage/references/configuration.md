# Current Morph Configuration

Read this for setup, model settings, thinking, recaps, process waits, host execution,
database storage, hooks, rewind, memory/context budgets, or config changes.
The matching-version manual remains the full reference. In a source checkout,
check `config.toml.example` and `src/config/schema.c` before proposing unfamiliar keys.

The pinned turn-question summary is automatic in interactive chat and has no
configuration key. It follows the latest turn or the turn being browsed in history.

## First Run

On macOS, after building, run `python3 scripts/create-macos-app.py --binary
build/bin/morph --output ~/Applications/Morph.app` from the checkout. Omit `--binary build/bin/morph` for a launcher
without a fixed CLI path. For **Start Web**, **Open Web**, automatic port
selection and the status popover with **Edit Config…**, **View Log** and **Stop Web**, see
`*morph-web-macos*` in `morph-fastcgi.txt`. Start Web rechecks
`~/.morph/web/config.toml` and supplies its matching saved keys to FastCGI
before launch. Stop and start Web to apply changes to an existing process.

To edit Web settings, click the status symbol beside the Web button. The
**Web configuration** section shows the full path for copying. **Edit Config…**
opens the Web file without changing the terminal configuration selection.
If missing, the file is created only when you save. **Save & Close** refreshes
the shared API key fields. For **Managed separately**, use the original
service script to restart Web.

**Updates…** compares installed `morph` and `morph-fastcgi` Homebrew versions
with the oxund/morph tap on GitHub. **Update…** requires confirmation. Stop
Homebrew Web before upgrading it. The launcher identifies local builds and
blocks upgrades that would replace a local command. It does not update itself
or a separate Web release. See `*morph-quickstart*` in `morph.txt`.

The launcher scans `~/.morph/*.toml` and remembers the last terminal config,
including files chosen with Choose Configuration…. Initially `config.toml` is selected when
available. Workspace defaults to `~/Work`; Choose… selects or creates a folder.
Start Session passes the choices as `-c` and `-w`; Cancel exits.

The Terminal dropdown lists installed Kitty, iTerm2 and Ghostty applications.
It remembers your selection as soon as you change it and restores it next time,
including after cancelling the window. With one installed terminal, its name is
shown without a choice. If the remembered terminal is unavailable, the launcher
falls back in Kitty → iTerm2 → Ghostty order. Ready shows the selected terminal's
path, and Start Session opens that terminal. Check Again refreshes the installed
terminal list.

**API Keys** combines all nonempty `api_key_env` entries from the selected
terminal config and the Web config, including nested tables and arrays. Each
name appears once with a Terminal, Web or Terminal + Web label. The app checks
Keychain name metadata without reading secrets or asking for authentication.
Missing terminal keys expand the form. Web-only keys do not block a terminal
session. Click the heading to toggle the form. Leave saved fields blank to
retain existing values. **Save Keys** saves edits without starting a process.

The single encrypted generic-password item uses service `morph.app.credentials.v1`
and the current username as account. Only variable names are nonsecret metadata.
After upgrading from per-key storage, users must enter API keys once in the App.
Old `morphctl.*` entries are deliberately not read, migrated, changed or deleted;
the CLI can still use them. App key edits do not update those old entries.

On Start Session, validate inputs, read the existing bundle at most once, merge changes
and save one bundle if needed. A new bundle requires no secret read. Literal `api_key`
values require no Keychain entry. A terminal config error or failure to read
or save required keys stops launch. The refresh button retries. Saved changes remain if terminal
startup subsequently fails. Only required variables are passed to Morph.

For Start Session, the app sends credentials through a one-use Unix socket in a private directory.
Both peers check user, executable path and code-signing identity; the helper also
checks the config fingerprint. It exports the received values and execs Morph
without querying Keychain. The App waits for acknowledgement. Timeouts and
cancellation clean up the socket. Secrets are never displayed, logged, put in
arguments, regular files, TOML, App resources or preferences. Preferences store
only the selected config path and terminal identifier. Authentication may be needed for the single bundle
on Start Session; it is no longer requested per API-key item.

Kitty uses a dedicated single-window profile: hidden tab bar, disabled window/tab/split shortcuts,
retained copy/paste/scroll/zoom/close shortcuts and existing fonts/theme. Exiting
Morph quits that Kitty instance; Dock still shows Kitty. Menus/external controls
are not fully blocked. Other instances/config files and the other terminals'
behavior are unchanged. Missing supported terminals offer Kitty installation via
Homebrew. Apple Terminal is used only for dependency installation. iTerm2 may require automation permission.

Keep the App's bundle identifier and signing identity stable across updates. The
builder selects a unique Developer ID Application certificate, or a unique Apple
Development certificate. `--sign-identity <identity>` selects explicitly. It fails
without a suitable identity; `--sign-identity -` explicitly requests an ad-hoc test
build, whose updates may require authorization again.

Creating the launcher requires Swift from Xcode Command Line Tools and Python
3.11+. Omit `--binary` to build a distributable launcher that finds Morph through
the user's initialized login-shell PATH. `--binary` optionally prefers a local
executable while it exists. Remove the existing App before rebuilding.

Quick Setup checks dependencies in the background. Install Homebrew at
https://brew.sh if missing, then click **Check Again**. **Install Morph & Web…**
installs the default CLI and Web packages together. If only one is missing,
choose **Install Morph…** or **Install Web…**. The launcher runs
`brew tap oxund/morph`, then `brew trust --formula` when supported and
`brew install` for the selected formulas (`oxund/morph/morph`,
`oxund/morph/morph-fastcgi`). Custom `--formula` values use `brew install`
directly and Web remains a separate step. Finish in Terminal and click
**Check Again**. **Skip Web** remembers a CLI-only setup. **Set Up Web…**
returns to installation. An executable `~/.morph/web/service` or `morph-web`
satisfies the Web check. A legacy service marked **Managed separately**
keeps its original start and stop scripts. See `*morph-web-macos*`.

Missing Python offers `brew install python@3.14`. The launcher uses a
Python 3.11+ interpreter from the resolved PATH, with the recorded build
interpreter as a final fallback.

If Kitty, iTerm2 and Ghostty are all missing, Install Kitty… runs
`brew install --cask kitty`. Check Again must find a supported terminal before
Start Session becomes available. Existing supported terminals are reused.

Quick Setup and New Session are separate pages in one window. Quick Setup shows
an environment stepper for Homebrew, Morph, the detected terminal (Kitty by default)
and Python, then Web. Completed steps turn green. The next missing step provides its
installation action. Check Again refreshes the status asynchronously.

When ready, the completed steps remain visible briefly, then the page slides
left to New Session without closing or repositioning the window. Configuration
scanning and saved-key checks finish before the session form appears. The page
transition keeps the window size fixed until the slide finishes. The window
then fits the visible form. With macOS Reduce Motion enabled, the pages
crossfade. The shared API Keys form and launch controls stay below both pages.
A compact Ready status appears beside the New Session heading.
Click Ready to expand or collapse the environment details. The panel shows the
selected Homebrew, Morph and Python executable paths, the selected terminal
application path, the Web controller or skipped status and the shell used
for the latest check. Paths are selectable for copying; long
paths wrap. Check Again returns to Quick Setup and refreshes all paths
asynchronously; a successful check advances to New Session again. Preview mode
labels these paths Simulated instead of presenting them as detected installations.

Environment checks initialize the account's default shell in an interactive
login session on a worker, with a 10-second total deadline and bounded output.
Startup banners are separated from environment data. zsh reads its normal login
and interactive startup files; bash follows its login-file rules and reads
.bashrc only if the login profile sources it. Other shells use their own startup
rules. The launcher does not source individual dotfiles itself.
Each Check Again refreshes the environment snapshot. Executables follow PATH
order (including ~/.local/bin when configured); /opt/homebrew/bin and
/usr/local/bin are appended as fallbacks. An explicit --binary remains preferred.
Python must pass a Python 3.11+ compatibility probe. Shell failure or timeout is
shown as an environment error with retry, rather than as a missing installation.
Configuration inspection and session execution reuse the resolved environment
and selected paths. Terminal startup uses a minimal /bin/sh bootstrap without
reloading shell profiles; the private launch channel restores the snapshot while
preserving terminal-specific variables such as TERM. Credentials remain on the
private channel and are applied last. No environment dump is stored on disk.
Aliases and shell functions are not executable dependencies.

The stepper connects numbered circles at their centers; completed connections
turn green. A compact accent-tinted task strip presents the next installation
and Check Again actions. Command details appear in its tooltip. Missing terminal
setup offers Kitty; an installed iTerm2 or Ghostty is named in its step.
For a safe UI demonstration, run `open -n Morph.app --args --preview-setup`.
Preview buttons advance simulated states without opening websites or installing
anything; session launch stays disabled in preview mode.


The configuration row’s `•••` menu groups Choose Configuration…, New
Configuration…, Edit Configuration… and Move Configuration to Trash…. Workspace
keeps its Choose… button. The collapsed API Keys row shows the saved key count;
routine ready hints are hidden until expanded. Errors and missing-key guidance
remain visible.

The launcher uses native AppKit forms, a path control for the workspace, and a
disclosure triangle. Small key forms are inline with unclipped focus rings;
large forms scroll. Standard File/Edit/Window menus support editing shortcuts,
Cmd+O for configuration and Shift+Cmd+O for workspace. File selection uses a
reused asynchronous system sheet; cancelling leaves selections unchanged.
Config scanning runs in the background. The main action is Start Session, or
Save & Start when entering new key values.

Run `morph`, or `morph -c <new-config-path>`, in an interactive terminal with a
missing config. Use `morph setup` or `morph setup -c <path>` to reconfigure an
existing installation. There is no separate `--setup` flag. Setup follows Role →
Overview → Save, using inline, append-mode choices instead of a full-screen UI.
Completed answers remain in scrollback. Small terminals use compact choices.

For an existing configuration, `morph setup -c PATH --model-patch models.toml`
merges a file containing only model settings. It accepts named model options,
capability tables and timeouts. Include every desired alias when supplying a
`models` array. Morph validates the merged configuration and backs up the
original before publishing changes. Restart with the same path. Check `/config`
for image and video timeouts, polling intervals and concurrency limits.

```toml
[model.image]
connect_timeout_seconds = 30
idle_timeout_seconds = 300

[model.video]
poll_interval_seconds = 5
poll_idle_timeout_seconds = 180
poll_timeout_seconds = 600
```

- Choose a role first. Video creator requires four model sections: text,
  vision, image, and video. Photographer requires text and vision; Photo editor
  and Designer require text, vision, and image. Other roles require text.
  Audio generation is optional for every role. Required models are prefilled
  and cannot be disabled; credentials can be completed later.
- Accept defaults directly when keys are ready, or select a specific model to
  edit it. Every editing page identifies Text, Vision, Image, Video or Audio, the provider
  and current model. Connect accounts and save collects only missing accounts;
  matching missing provider credentials are shared across default models.
  Save for later skips connecting. Secret input is not echoed into the transcript.
  Setup writes only one nonempty credential field per model: `api_key` or
  `api_key_env`. Reconfiguration removes the unused counterpart.
- Setup adds Exa for all roles, Playwright for development/research, macOS
  Computer Use for development and visual roles on macOS, and a disconnected
  Figma desktop entry for designers. Existing MCP definitions are preserved and
  deduplicated. Missing local launchers leave their defaults disconnected;
  packages may download on first connection. See `docs/setup-mcp.md`.
- Setup writes legacy media, read-only and host settings. The runtime uses the
  explicit `[permissions]` policy, or maps these legacy settings to Ask. Check
  `/permissions status` to see the active policy.
- Model settings expose Account, a Thinking choice for the DeepSeek adapter, and
  Advanced settings. Advanced contains the model/endpoint, URL, credentials,
  context window, and output limit. Unknown/custom endpoints need their required
  fields filled in before continuing.
- The DeepSeek text preset enables thinking with high effort. The vision preset disables thinking.
  On means more time to reason; Off favors quicker replies. Text and Vision choices
  are independent. Switching providers resets provider-specific setup choices.
- Model capabilities beyond the selected role requirements are optional and
  separately configurable. The final review can reopen any capability for changes.
- Arrows/Tab move, Enter selects, Esc goes back, and Ctrl+C exits. Cancelling a
  selection or edit preserves the previous accepted value. Cancelling setup writes
  no config. Explicit reconfiguration preserves other settings and backs up the
  old config before replacement. Unchanged fields, comments and table formatting
  are preserved. Existing prompt sources can be kept or replaced
  with a new role snapshot without changing the original files.
- Save and exit saves the config and always exits without opening the agent.
  Run Morph again to load the saved configuration. With missing credentials the action is
  Save for later; Morph prints each needed export once and exits after saving.
  Relaunch after setting those variables. Do not promise an API connection test:
  a Ready account means a configured/exported key is present, not verified by the provider.


The macOS launcher’s New Configuration… menu action (Cmd+N) creates a private `.toml` file from
its bundled template based on `dev.toml` (without the personal iOS permission
profile) and opens a built-in plain-text editor. Edit
`provider`, `model`, `api_base`, and `api_key_env`; the last field is an environment
variable name, not an API key. Edit Configuration… opens the selected configuration. The editor
supports undo, Cmd+S, and Save & Use (Cmd+Return), which selects and reloads the
saved configuration. Invalid TOML can be saved as a draft but cannot be used.
Closing edited text prompts to save or discard; an externally changed file is
not overwritten. Close the editor before starting a session.
The configuration menu’s Move Configuration to Trash… action confirms before moving the selected config to
Trash, then selects another available config. Saved Keychain credentials remain.
Close the editor before deleting a config.
The launcher displays each full credential variable name above its input; long
names wrap instead of being truncated. Overflowing forms reserve space for
focus rings and scroll focused inputs into view during keyboard navigation.

## Model Roles and Adapters

| Section | Workload | Available adapters |
| --- | --- | --- |
| `[model.text]` | Conversation, planning, tool selection, text answers | `openai-chat-compatible`, `openai-responses`, `deepseek` |
| `[model.vision]` | Image understanding/OCR through `img_qa` | Chat adapters; the selected model must support vision |
| `[model.image]` | Image generation and editing | `openai-images`, `volcengine-images` |
| `[model.video]` | Video generation | `volcengine-videos` |
| `[model.audio]` | Optional music, speech, effects and ambience through `audio_gen` | `volcengine-audio` (Ark Seed Audio 1.5) |

`provider` identifies the service; `model` identifies its model or deployment;
`api_base` is the service's base URL; `adapter` selects request/response behavior.
A custom proxy may require an explicit adapter even when its provider label differs.

The Volcengine image and video adapters preserve original local PNG/JPEG reference
bytes, dimensions and embedded metadata in their Base64 payloads. This includes Seedream
outputs and other PNG/JPEG references; filenames and the current image model do
not determine preservation. Image generation no longer downscales references to
2048 pixels; video generation no longer downscales them to 1024 pixels. The image
generation output size controls the generated image, not the reference dimensions.
Shared file/dimension/pixel limits still apply; oversized inputs fail rather than
being reduced to fit. Other decodable formats retain the existing PNG conversion.
For portrait references, use original generated files rather than screenshots,
thumbnails or edited exports. Ark's trusted-input rules additionally require
supported Seedream text-to-image models, the same Ark account and a 30-day
validity window. A style-only image reference or a storyboard composed from
portraits produces an image-to-image result outside this text-to-image category.
Preserving bytes alone does not guarantee acceptance. Consult
the [official portrait-input guide](https://www.volcengine.com/docs/82379/2608626#trust-model-output)
for current eligibility and other content checks.

When omitted, a chat adapter is inferred as `deepseek` for provider `deepseek`,
and `openai-chat-compatible` otherwise. `openai-responses` must be explicitly
selected. It supports native freeform custom tools. For `img_qa`, set the
adapter on `[model.vision]`. Responses sends `input_image` to `/responses` and
uses `max_output_tokens`. Chat sends `image_url` to `/chat/completions`.
An unrecognized explicit adapter fails configuration. DeepSeek-specific
message rules apply only to the DeepSeek adapter.

`context_limit` budgets input/context; `max_tokens` limits generated output.
They are not interchangeable. Setup enforces an output limit below the context
window and applies known ceilings for exact preset model IDs. Changing a model
resets its editable token defaults; unknown deployments do not inherit a known
model's advertised limits just because their names share a prefix.

For text/vision, the runtime defaults are `max_tokens = 4096`,
`timeout_seconds = 300`, and `retry_count = 3`. Setup may write different explicit
model defaults. Inspect the active section instead of replacing it with generic
values. `retry_count` accepts 0–10 and counts retries after the first request for
transient HTTP responses and auxiliary model calls. During main/sub-agent turns,
retryable connection failures before any response/output reconnect indefinitely
with delays of 5, 10, 20, 40, then 60 seconds (capped). The activity region above
the input shows `Reconnecting`, the attempt and countdown; Esc cancels promptly. A successful
response restores normal activity. Authentication/configuration failures stop;
429/5xx keep the finite budget and honor Retry-After. Interrupted partial output
uses the separate finite continuation budget; uncommitted tool calls are discarded.
`retry_count = 0` disables text and vision retries and stream recovery. Auxiliary
calls such as session titles, recaps and reviewers do not reconnect indefinitely.

## Local media testing

From a source checkout with FastCGI, FFmpeg and ffprobe available, run
`python3 scripts/mock-server/test_agent.py` for a fully local scripted turn.
It creates a poster, checks it once with `img_qa`, animates it, then uses both
files in a second video request. The mock accepts local MP4 and MOV reference uploads. It tracks
their hashes through submission and cleanup. The first image supplies the
visual content. Each request, including upload headers in the body, must fit
within 32 MiB. External video URLs are rejected.
To test real planner decisions, start `python3 scripts/mock-server/server.py`,
export `MORPH_MOCK_KEY=mock-only` in the client environment and replace the
complete vision, image and video sections, including aliases, in a separate test
configuration with `scripts/mock-server/media.toml`. The default endpoint is
`http://127.0.0.1:9900/api/v3`. The mock vision model returns a fixed simulated
pass for image questions so the planner can accept the test pattern without
regenerating it. It performs no visual inspection or OCR. Other configured
providers, including a real text model, can still bill.
See `scripts/mock-server/README.md` for scenarios, timing and coverage.

## Seed Audio Generation

Audio has independent configuration and credentials. It is disabled until its
model is configured; it never inherits another role's model. Setup's optional
Audio tab uses `doubao-seed-audio-1-5-261128` with a 600-second request timeout.

```toml
[model.audio]
provider = "volcengine"
adapter = "volcengine-audio" # May be omitted for this provider.
model = "doubao-seed-audio-1-5-261128"
api_base = "https://ark.cn-beijing.volces.com/api/v3"
api_key_env = "VOLCENGINE_API_KEY"
timeout_seconds = 600
extra_body_json = '{"watermark":true,"audio_config":{"speech_rate":0}}'
```

Export the named variable before starting Morph. The adapter uses the
[official Ark audio generation API](https://docs.volcengine.com/docs/ark/generate-audio-api?lang=zh),
`POST /contents/generations`, synchronously. The older Seed Audio 1.0 OpenSpeech
endpoint uses a different protocol and is not supported by this adapter.

When enabled, `audio_gen` is the first choice for new music, songs, voiceovers,
dialogue, effects and ambience, including with a replacement system prompt.
Pass just the prompt for ordinary text-to-audio requests. The tool resolves
the session selection or configured default. Omit `model` and `model_key`
unless the user or workflow explicitly specifies a selection.
Honor explicit requests for another generation method. For edits,
reuse existing audio and use media tools to trim, mix, sync or replace tracks.
If generation fails, report the problem and ask before using local synthesis.

`audio_gen` requires a prompt of 1-10000 Unicode characters. Instrumental music
and environmental sounds need no dialogue. For speech, include the exact lines
and describe the voices and timing. See the [Seed Audio 1.5 examples](https://docs.volcengine.com/docs/ark/seed-audio-1-5?lang=zh).

It accepts up to six ordered `reference_audios` (local
MP3/WAV, HTTP(S), `speaker://` or registered `file://file-v-` voice IDs), one
`reference_image` (local/HTTP(S)), or one `reference_video` (HTTP(S)/`tos://`).
Audio and video references may be combined; images cannot accompany either.
Local audio reads are authorized and limited to 15 MiB each, images to 10 MiB.
Reference audio must be 2-30 seconds each, at most 180 seconds total; MP4/MOV
video must be 4-360 seconds. The service validates duration and dimensions.

`output_format` supports `wav`, `mp3`, `pcm`, `ogg_opus`; `sample_rate` supports
8000/16000/24000/32000/44100/48000 Hz. Opus requires 48000 Hz. Call arguments
override these settings in `extra_body_json`; other provider settings such as
`audio_config` and `watermark` remain. A successful response may omit its format;
Morph then uses the effective call/configuration format, or WAV by default.
Request, response-format and download errors report their stage.
`model`, `content`, `include` and
`dubbing_config` cannot be overridden. Track separation, video dubbing and
subtitle output are not exposed. Generation and downloads support cancellation;
generation is not automatically retried or polled.

The tool returns the saved path, format, duration and an audio artifact.
Outputs and generation recipes are recorded using `[model.audio]` provenance.
Files go to `general.output_dir`. The provider's duration is retained as
`audio_duration_ms` in `model_audio` usage metadata; local credits currently do
not price audio duration. See `*morph-model-audio*` for the complete contract.
FastCGI uses the same model and tool configuration, saving audio in each user's
output mount. Generated WAV/MP3/Ogg use authenticated browser playback and file
downloads; browser codec support still applies. Raw PCM is downloadable.

## DeepSeek Thinking

A complete text configuration using the DeepSeek adapter:

```toml
[model.text]
provider = "deepseek"
adapter = "deepseek"
model = "deepseek-v4-flash"
api_base = "https://api.deepseek.com/v1"
api_key_env = "DEEPSEEK_API_KEY"
context_limit = 128000
max_tokens = 32768
timeout_seconds = 300
retry_count = 3
extra_body_json = '''{"thinking":{"type":"enabled"}}'''
```

These token values are a configuration example, not the model's maximum capacity.
Export `DEEPSEEK_API_KEY` before launching Morph. To turn thinking off, change
`thinking.type` to `disabled` inside that same JSON object. For an existing config,
preserve its other JSON fields; do not overwrite them with a replacement example.
If the user also requests an effort level, it belongs in the JSON object as
`reasoning_effort`, not as a top-level Morph TOML key. Use only values supported
by the selected model/provider.

The DeepSeek adapter replays available reasoning fields and handles synthetic
context summaries for thinking requests. Thinking-specific tool-choice and message
conversions are adapter-local; changing providers does not rewrite shared history.
Setup writes an explicit thinking setting for each DeepSeek model role. Inspect `extra_body_json` and the adapter before answering
whether thinking is enabled; do not infer it from a screenshot or filename.

For DeepSeek vision, use a vision-capable model such as the source preset
`deepseek-flash` under `[model.vision]`; the text preset is not automatically a
vision model. Check the matching manual/provider capabilities before changing it.

`extra_body_json` must be a JSON object encoded as a TOML string. It merges
provider-specific fields into the request but cannot replace Morph-managed fields
such as `model`, `messages`, `tools`, `stream`, or output limits. See the manual for
the selected adapter rather than copying a different provider's thinking syntax.

## Named Model Options

`[model.text]`, `[model.image]`, `[model.video]` and `[model.audio]` accept
`models = ["fast", "quality"]` alongside existing defaults. Define each option
in `[model.<type>.<key>]` with its own nonempty `model` string. The parent
`model` retains its original upstream-ID/default meaning. For example:

```toml
[model.image]
model = "original-image-model"
models = ["fast", "quality"]

[model.image.fast]
model = "org/fast-model:version.2"

[model.image.quality]
model = "quality-image-model"
timeout_seconds = 600
```

Keep provider/adapter/authentication in the parent as before. Options inherit
those fields and other defaults, then replace explicit fields (including numeric
zero and the entire `extra_body_json`). A different provider requires its own
`api_base` and `api_key_env` or private `api_key`; inherited authentication,
adapter and extra body are cleared. Changing adapter also clears extra body.
Explicit credentials replace inherited credentials; an option cannot specify
both nonempty `api_key_env` and `api_key`.

Keys are case-sensitive ASCII identifiers beginning with a letter, followed by
letters, digits, `_` or `-`, up to 63 bytes. Configuration field names are reserved.
Every listed key needs a matching table and model. Duplicates, unlisted tables,
unknown child fields and invalid effective text token budgets fail validation.
Real model IDs remain strings, up to 127 UTF-8 bytes. Each type allows 32 options;
model definitions with options fit within a 64 KiB serialized snapshot.
Old configurations with no `models` field retain their existing behavior.

Core `model.get` returns `model_options`, `model_keys`, `models_available` and
`model_catalog`, with public model/provider/adapter/capability/estimate metadata
for each configured option and the original default. No credentials or endpoints
are included in the catalog.
Each entry also has `controls`: labeled `sizes`, a `default_size`, `durations`,
`default_duration`, `min_duration`, `max_duration` and `duration_mode`
(`none`, `exact`, or prompt-guided `target`). Known models expose supported
presets; unknown models expose defaults without guessed capabilities.
Select through `model.update` with `session_id`, `type` and `model_key`; `type`
defaults to `text`, and an empty key restores the original configured default.
Selections survive unload/restart. Removed saved keys block execution and remain
visible as unavailable until explicitly replaced or reset. No credentials are
saved with selections. Text selection switches the full connection, adapter,
generation parameters and tokenizer/context/compression budget.

Media tools accept a per-call `model_key`. Only video and audio also accept
a legacy raw `model`, exclusive with `model_key`.
Each call gets an independent client under normal access, approval and quota
checks, without changing session selections. Explicit `model_key=""` selects the
original configured default; omission preserves the session's current binding.
The Web Canvas uses configured
options only, selected by `settings.model_key`. Each workflow step switches its
complete connection through an independent media client or Chat child. Raw model names on old boards remain
readable but must be replaced with a configured choice before execution. Unknown
keys fail before a workflow starts. Catalog failures disable selection and offer
Retry. Changing a step's output type clears its previous model selection.

The example config includes Volcengine Seed text Lite/Mini, Seedream Flash/Pro,
Seedance Mini/Fast/standard, and an optional Seed Audio 1.5 option. Text options
disable thinking for the current compatible chat adapter, which does not replay
Ark encrypted thinking. Model availability still depends on the account's enabled
models. Sources: [official model catalog](https://docs.volcengine.com/docs/ark/model-list?lang=en),
[video model guide](https://docs.volcengine.com/docs/ark/video-generation-tutorial?lang=en).

## Resuming with Another Model

A session preserves conversation history and its working directory. On resume,
Morph uses the current `[model.text]` connection as a whole: model, provider,
API URL and credentials. Saved `model_key` selections instead resolve their
configured type/key definition, including its connection. A historical session
model name cannot override a connection.
Use a complete configuration when switching providers, for example via `-c`.
Use `/model` (alias `/m`) for the CLI text picker, or `/model image`,
`/model video`, `/model audio` for another type. `/model <type> <key>` selects
the complete configured connection for the current conversation; the runtime
saves the alias for resume. `/model <type> --default` restores that type's original
default. An alias named `default` is still selected with `/model <type> default`.
Unknown typed keys fail without falling back to raw model IDs. Left/Right switches
between Text, Image, Video, Audio and Mode. Up/Down moves the cursor and Enter
applies the choice. Current marks the active selection. The list shows model IDs
with aliases in brackets for duplicate IDs. The highlighted choice shows its
alias and provider below the list. The session retains the full model ID
(up to 127 bytes) even when the display clips it. Use `/model list <type>`
for all presets.
Opening or cancelling the picker leaves sessions unchanged. Confirming a model
creates a session if needed. Esc or Ctrl+C restores the draft.
Replace or reset any missing saved key.
`/model status` shows all four bindings, and `/model list [type]` lists the public
catalog without connection URLs or credentials. These queries work during a
turn; binding changes wait until the turn finishes. `/model mode` opens the
Normal/Ultra collaboration picker; `/model normal|ultra` preserves model bindings.
Vision remains configured separately and has no alias selection command.

An explicit `/model raw <name>` (legacy `/model <name>`, or protocol `model`) chooses a model on the
current connection for this running runtime; it survives unloading the session
engine. CLI renames and session switches keep the connection for this run.
If restoring the connection fails, select `/model text <key>` or
`/model text --default` before resending. Restarting Morph drops the raw ID.

## CLI Media and Recovery

Check `/model list image` or `/model list video` for the complete capability
list, including per-type and total reference counts, clip durations, edit
support, sizes, ratios and any configured unit cost. Repeat `/attach <path>`
for ordered files before sending a prompt. Relative paths use the current
conversation workspace. Quote paths with spaces. `/image`
accepts images only. `/attach --clear` clears pending command attachments.
Pasting local paths inserts numbered labels. Tool permissions, allowed formats
and [reference limits](#reference-limits) still apply. `/render <path>` plays
audio or video with mpv and `render.mpv_args`. Use matching format, channel
and sample rate options for raw PCM. JSON mode reports the path. Generated
audio has an Open audio link in interactive chat.

In the original conversation, use `/video-jobs list [key]` and
`/video-jobs resume TASK_ID [key]` with the original video binding. Omit the
key for the current choice, or use `--default` for the configured default.
Send or clear pending attachments first. Both commands use normal Chat turns
and text model tokens. The CLI primary agent can query `list_video_tasks`,
which dispatches only `vid_gen` action `list` with an optional `model_key`.
Check for the saved ID before requesting `vid_gen` action `resume`. Avoid a
new submission when a provider may have accepted the job.

The selected adapter interprets the provider code. An explicit `adapter`
overrides inference from `provider`, including for custom gateways. A
Volcengine `ModelNotOpen` or `InvalidEndpoint.ClosedEndpoint` refusal and
an OpenAI image `model_not_found` can produce `endpoint_closed` with
`change_model`. Try each compatible configured model once if switching is
allowed. Keep the prompt and inputs. A failed endpoint is skipped across
aliases for the turn, including direct video or audio model overrides.
The API base, credential and upstream model identify it. Credential failures
at submission can affect multiple models on the same account. Report the
blocker when no compatible alternative remains.

Use the recovery `phase` alongside the retry policy.

| Phase | Next action |
| --- | --- |
| `prepare` | For `after_correction`, correct each locally rejected call independently. For `preparation_failed` with `prepare_again`, check references and connectivity. Respect any review decision. |
| `submit` | An uncertain submission can be billable. Inspect the provider before making another request. |
| `query` | Keep the accepted task ID. Resolve authorization issues and resume on the original video model. |
| `download` | A missing or invalid file may already be billed. Resume the accepted video or inspect provider output for synchronous media. |

For decode requirements, size limits and validation of downloaded results,
see `*morph-tool-recovery*` in `morph.txt`.

In interactive chat, the failed call keeps its error in the conversation.
Press Ctrl+T to see the retry policy and other diagnostics under Recovery for
that call. Plain output retains recovery guidance.
A failed `morph -p` exits with status 1 even with `--events json`.
A `tool.recovery` event can carry retry policy, reason, failure stage, input
index and provider code. Check the stored tool result if the live lookup
times out. Approval requests can include `agent_id`, `source_turn_id` and
`reason`. In `/subagents`, refresh a stale child turn before interrupting it
with K.

## Usage Accounting and Cancellation

Already incurred model usage remains recorded in credits and the shared agent
budget when a turn is cancelled. Other database operations retain cancellation.
Turn messages, history and token totals commit atomically. History repair also
commits atomically and rejects a stale proposal if history changes concurrently.
Cancelling history preparation leaves stored history unchanged.

## Recaps, Titles, and Details

- `/recap` uses the current text model in a separate background request to summarize
  recent user messages and final answers. It excludes tools/reasoning, does not
  compress the context, and does not add a new message to model history.
- `[general] auto_recap = true` is the default. Automatic recaps require terminal
  focus reports, 30 minutes both unfocused and idle, and at least 3 completed turns.
  Between recaps at least 2 more completed turns are needed. New input/session
  navigation invalidates older requests; returning focus cancels automatic work.
  Focused idle sessions skip automatic progress polling, so it does not cold-load
  a session actor or interfere with rename/start requests. Pending manual recaps
  continue to receive progress updates.
  Manual `/recap` prepares its request on the command worker; the composer stays
  editable during session loading, and late replies do not replace another
  session's recap state.
- To disable only automatic recaps:

  ```toml
  [general]
  auto_recap = false
  ```

  Manual `/recap` remains available. No dedicated recap-model setting exists.
- Automatic session titles are model summaries generated in the background on
  the first turn of an automatically created session. They are not text truncation
  or periodic renaming. `/rename` controls the session name manually. No separate
  title-model setting exists.
- Thinking is shown as a one-line live preview, with an ellipsis for hidden text.
  Ctrl+T opens current-turn reasoning and tool details; Ctrl+T or Esc returns to
  the conversation. Do not describe the preview as discarded reasoning.

## Permissions, Hooks, and Rewind

Permission presets use three independent dimensions:

| Preset | Access | Approval | Reviewer |
| --- | --- | --- | --- |
| Ask | `workspace` | `on_request` | `user` |
| Auto | `workspace` | `on_request` | `model` |
| Full | `full` | `never` | `user` |
| Read Only | `read_only` | `on_request` | `user` |

Use `/permissions status` to inspect the current policy and `/permissions mode`
to select a preset. Existing authority runs directly; operations needing review
cannot proceed with approval `never` or an unavailable approval adapter. Auto
uses an isolated text client; optional `[model.approval]` overrides its connection.
Legacy host/network/HITL flags do not grant authority under the shared policy.
Footer model and permission snapshots do not make a new message fail as busy.
Applying a model-mode or permission selection saves it on the command worker;
the composer stays editable and the original command receives the result. Policy
changes retain the restrictions on changing settings during active work.

### Child environments

Check `*morph-environment*` in morph.txt. For shell and dynamic tools the defaults are

```toml
[permissions.environment]
inherit = "all"
filter_secrets = true
exclude = []
include_only = []
```

Choose `all`, `core` or `none`. Name filters accept case-insensitive `*` and `?`.
Includes narrow the result and cannot restore exclusions. Shell commands skip
login profiles. Export development variables before launching Morph. Full skips
the secret heuristic for shell commands. Dynamic tools keep the configured
heuristic. Protected model, database, HTTP MCP and internal credential names
stay out of child environments in all modes. Variables never authorize paths.

For missing stdio MCP variables, forward only the names the server needs via
`env_vars = ["LOCAL_TOKEN"]` in its `[[mcp.servers]]` entry or
`morph mcp add local --env-var LOCAL_TOKEN -- local-mcp`. Literal `env` values
are stored in the config and override forwarded values. Hooks receive core
variables. Executable extensions use their manifest. Restart Morph after edits
and check with `morph mcp test local`. Verify presence without printing values.

### Package manager directories

Check `/permissions status` and the path reported by the tool. In a sandbox,
an existing cache or an environment variable such as `CARGO_HOME` or
`npm_config_cache` does not grant directory access. Startup leaves third-party
directories alone. Full Access runs shell commands on the host.

For a disposable cache, choose a writable temporary directory. For a persistent
cache outside the approved roots, use `request_permissions` with the exact
directory in `permissions.file_system`. Request only the operations needed.
An installer that reads cached packages, writes files and removes locks may
need `read`, `write` and `delete` together. The default scope is one turn.
Approval leaves the filesystem unchanged. The tool creates its own directories.
On macOS, the approved directory's parent must exist. On Linux, choose a new
cache under an existing writable root because Landlock needs an existing path.
Check network access separately. See `*morph-package-paths*` in `morph.txt`.

### Tool arguments

Before executing a JSON tool, Morph checks common schema constraints including
required fields, types, enum values, numeric bounds, string and array lengths,
and closed objects. An invalid_arguments response identifies the tool and the
offending field or object. Correct the request before retrying. Dynamic tools
must declare the fields they accept when additionalProperties is false.
Tools still enforce domain-specific rules and normal permissions.

### Tool concurrency

Bind by registered name. Quote dotted names, for example
`[concurrency.tools."server.tool"]`. Use up to 32 tool overrides and 32 groups.
Restart Morph after editing. Example settings for a shared GPU and an independent
video generation API follow.

```toml
[concurrency.groups.gpu]
max_concurrency = 1
max_queue_size = 32
queue_timeout_seconds = 300
scope = "host"

[concurrency.groups.video_api]
max_concurrency = 3
scope = "process"

[concurrency.tools.vid_gen]
group = "video_api"
max_concurrency = 2
```

| Setting | Behavior |
| --- | --- |
| `groups.<name>.max_concurrency` | 1–1024 simultaneous tool calls, default 1 |
| `groups.<name>.max_queue_size` | 0–65535 local waiters, default 32. Zero rejects excess calls. |
| `groups.<name>.queue_timeout_seconds` | 1–86400 seconds, default 300 |
| `groups.<name>.scope` | `process` by default, except `gpu` defaults to `host` |
| `tools.<name>.group` | Overrides manifest `[execution].concurrency_group`. Group names use 1–63 ASCII letters, digits, hyphens or underscores. |
| `tools.<name>.max_concurrency` | 1–1024. Can lower a manifest ceiling. Both group and tool limits apply. |

Misspelled fields inside `[concurrency]` are errors. Tools without either
constraint keep their existing behavior. Group declarations apply to matching
tools only. A standalone tool ceiling without a group applies per process.
Built-ins, MCP tools and extensions can share a group. This controls active
calls, independent of `agents.max_threads`. A returned shell session may keep
running after its tool has finished.

Host scope coordinates local processes of the same OS user sharing
`~/.morph/run/concurrency`. Use matching group and tool limits across clients.
A coordination failure prevents execution. Check ownership, directory permissions
and active capacity conflicts. Never remove live lock files. Process scope
shares permits among conversations and subagents in the service. Queue
positions, lengths and arrival order are local to each process. The CLI shows
the waiting group and local position, for example `Waiting for gpu (queue #1)`.
A blocked earlier tool can leave available capacity to a different tool.

Cancel waiting work through the owning turn. Queue wait precedes execution and
does not consume the execution timeout. The owning request deadline still
applies. A cancellation request for running work retains the permit until the
tool actually exits. Queue overflow and timeout require a new request. Restart
does not resubmit waiters. See `*morph-concurrency*`.

### Extension settings

Use each package's manifest `name`, rather than its directory name:

```toml
[ext.plugins.translate]
enabled = true

[ext.plugins.translate.config]
target_lang = "zh"

[ext.plugins.upper]
enabled = false
```

`enabled` defaults to true. Disabling skips package code loading and tool or
guardrail registration. Uninstalled package settings are retained without
installing anything. Restart Morph after changes.

Manifest `[config]` values are defaults; user tables merge recursively, while
arrays and scalars replace defaults. Types are preserved. Morph validates the
structure and the serialized section's 65535-byte maximum; the plugin validates
its business fields. Native tool plugins read `context->settings` through
`ext_run_v2`. Executable tool plugins declare `exec_context = true` in their
manifest to receive `context.settings` alongside JSON-RPC `params`. Legacy native
and guardrail entrypoints do not receive settings. Plugin `api_key_env` fields
are plugin conventions, without automatic environment substitution by Morph.
See `*morph-exts*` for installation and the bundled `morph-ext-development` skill
for the protocol.

Installed Ext packages have separate installation trust. `/ext install` shows
declared capabilities, paths, environment variable names, Mach services,
resource limits and build commands before asking to install and trust a package,
including packages with no build step. `--yes` accepts installation without a
prompt but still displays the summary. Packages installed externally are
considered already reviewed and trusted.

Ask, Auto, Full and Read Only do not restrict ordinary installed Ext calls or native
host services. Executable extensions use their own manifest sandbox. For packages
declaring `video_transform = true`, the host additionally authorizes input reads
and output writes under the session policy before processing. The named `gpu`
capability requests device access independently of queue configuration. Native plugins execute as trusted code with host access; TOML
declarations do not isolate their system calls. Cancellation, deadlines,
model usage/budgets and explicit hook denials remain effective. See `*morph-exts*`.

Hooks have separate definition and project-workspace trust. `/hooks` opens review;
`/hooks check` reports effective states. Review alone never executes a command.
Changed definitions need fresh trust. Use the exact digest-bound commands shown
by review; do not edit the database to bypass trust. Hook scripts run as the host
user. `[features] hooks = false` disables execution. See `*morph-hooks*` and
`docs/hooks.md` for source discovery and review details.

`/rewind` restores code, conversation, or both from a primary-turn checkpoint
while idle. Only primary-agent `apply_patch` changes are captured for code
restore; shell, manual and subagent writes are outside capture. External edits
cause conflicts rather than being overwritten. The model's `checkpoint` tool
restores code only. Rewind does not undo external side effects or billing.
See `*morph-checkpoints*` and `docs/checkpointing.md`.

## Storage and Memory Budgets

SQLite is the default database. PostgreSQL requires a build with
`-DENABLE_POSTGRESQL=ON`, then configuration such as:

```toml
[database]
driver = "postgresql"
url_env = "MORPH_DATABASE_URL"
tls_mode = "verify_full"
connect_timeout_ms = 5000
query_timeout_ms = 30000
```

Export the connection URL before launch; do not print credentials. The database
role needs schema migration permissions. In PostgreSQL mode, file sync omits the
legacy primary `data.db`; use database administration tools for database backup
and restore. TLS modes are `verify_full` (default), `verify_ca`, `require` and
`disable`; `ca_file`, `cert_file` and `key_file` select certificate paths. Use
`disable` only for an isolated local test server. The database role must own its
schema or have permission to create and migrate tables, indexes, triggers and
identity sequences.

Execution runtimes and workspaces belong to one host. FastCGI uses PostgreSQL
only for its independent Web store; per-user runtime stores remain SQLite. See
[FastCGI storage and isolation](../../../src/sapi/fastcgi/README.md#storage-and-user-isolation).

Use `[memory] max_reply_chars = 3000` for the injected memory character budget.
`max_context_chars` is a compatibility alias. The independent defaults
`capture_input_enabled`, `save_tasks_enabled`, and `learn_from_chats_enabled`
are all true; do not describe disabling one as disabling the whole subsystem.

The interactive `/memory` panel loads and searches asynchronously. Navigation,
search editing and Esc remain available while loading. Errors stay in the panel;
press R to retry. Closing it preserves the draft and discards late results.

Morph skips SQLite past tasks containing invalid UTF-8 or embedded NULs when
preparing replies and listing or searching memory. It leaves the original rows
intact. No memory reset or configuration change is required.

Model memory updates and preferences require evidence from the latest user
request. A newer input during preparation rejects the stale write without
changing the stored record or version. Reassess the latest request before retrying.

Context compaction defaults to running between tool iterations as needed.
`[context] tool_result_max_tokens = 8000` caps each retained result, including
its truncation marker. This token budget differs from exec's output byte caps.
`protocol_reserve_tokens = 4096` reserves framing/estimation overhead separately
from the text model's output budget. Project guidance has a combined default
`project_doc_max_bytes = 32768`; omitted files remain readable with `file_read`.
Prefer narrower searches and ranged reads before increasing these budgets.

## Dynamic Tool Permissions

Dynamic JavaScript tools follow `[permissions]` and the shared process sandbox
on both CLI and FastCGI. Calls use the ordinary tool review gate; approval does
not widen the sandbox. The runner derives its filesystem and network boundaries
from effective access and directory grants for the tool. Ask uses user review,
Auto uses model review, Full permits host execution without an approval adapter,
and Read Only prevents workspace writes even after a call is approved.
Source validation also evaluates top-level JavaScript inside this sandbox.

Image, Canvas and WebAssembly APIs have no separate capability switches. File
and image reads resolve relative to workdir; writes resolve relative to output_dir.
Shell commands launched by `morph.exec` inherit the runner's sandbox. Acquire any
needed directory grants through the shared permission flow before calling the
tool again. `morph.tool.call` is not implemented yet.

`[dynamic_tools]` retains enablement, storage paths, lifetime, source size, timeout,
output limits and management approval-routing settings. The
`create_requires_approval` and `promote_requires_approval` checks use the shared
policy and respect Full's existing authority.

Migration: remove `dynamic_tools.mode`, `[dynamic_tools.local]` and
`[dynamic_tools.server]` from old configurations; these keys now produce a
migration error. Configure access/approval/reviewer under `[permissions]` and
trusted directory roots under `[[react.permission_profiles]]`.

## Process Wait Budgets

Configure the maximum duration of an individual `background` collection call:

```toml
[exec]
max_wait_ms = 600000
```

For `poll` and `wait`, the model chooses an integer `wait_ms` in the inclusive
range `0` to `max_wait_ms`. The maximum defaults to 600000 ms (10 minutes).
This does not make every call wait 10 minutes: omitting `wait_ms` uses 30000 ms
(30 seconds), or the configured maximum if lower. `wait_ms = 0` reads immediately;
`wait_ms = 120000` waits up to 2 minutes. A completed process returns promptly.
The `wait` action continues collecting through intermediate output until exit,
a monitor observation, or its collection budget expires.
Asynchronous notifications do not suspend process output/exit collection.

`max_wait_ms` accepts a positive integer up to 2147483647. For example, setting
it to 1200000 permits waits up to 20 minutes. The tool schema advertises the
configured range. Explicit values outside that range, fractions, and non-numbers
are rejected rather than clamped; validation happens before writes or signals.
Results report the effective `wait_ms` and configured `max_wait_ms`.

This collection budget is separate from the command's execution timeout
(`exec` argument `timeout_ms`, defaulted from `exec.default_timeout_ms`). Increasing
the collection maximum does not extend a command's execution timeout. Changes
require a normal Morph restart with the active config.

Finite process sessions must be collected before ending a turn. `service: true`
marks a persistent server or watcher. `notify_only: true` skips turn-end collection
only for an explicit user request to run a task and notify them later. `/jobs`
inspects retained processes and can request a stop. Shell tools can be disabled
by the runtime/build or tool configuration; do not promise availability everywhere.

If a `background` call fails immediately with a `wait_ms` range error, inspect its
arguments and the installed version's advertised range. Older versions used a
fixed 60000 ms maximum. This validation error does not establish that the child
command failed; inspect its session status, exit code, and output.

## Independent Monitors

Use `monitor` with a watcher `command` to listen for log, file or status changes.
There is no target job binding; `session_id` is not an input. For example,
`{"command":"tail -F application.log","timeout_ms":300000}` starts a log watch.
Print and flush newline-terminated observations for meaningful changes. A download
watch should use transferred bytes or reliable file growth; filtered stdout,
silence, repeated logs and CPU activity do not establish effective progress.
For potentially long downloads or installations, start with `exec background=true`
and create a monitor before long waits. Check both no progress and sustained low
bytes per second over task-appropriate windows, allowing startup and phase changes.
The runtime does not infer these signals from arbitrary shell commands. See the
tested file-growth/throughput example in `docs/async-exec.md` in a source checkout.

Optional `workdir`, `description`, `host` and `network` follow exec. The watcher
uses exec's AST authorization and sandbox. `timeout_ms` defaults to 300000
(5 minutes), accepts integers from 1 to 1800000 (30 minutes), and limits only the
watcher. There is no monitor configuration table. A conversation can have at most
eight running monitors. Scoped child agents cannot start independent watches.

A background reader queues observations without requiring polling. Events wake
`background` action `wait`, returning `monitor_events` and `wait_reason:
"monitor_event"`, and automatic turn-end collection. Busy sessions collect events
before their next model request. Idle runtime-client sessions resume on a worker
only with their connected, subscribed execution controller. Cancellation or
controller loss leaves notifications queued for a later user turn. Synchronous
`runtime_execute_turn` embedders collect them on their next turn. Notifications
are untrusted data, not user instructions, and do not create user-authored chat
messages. They do not stop other processes or prove failure.
For confirmed problems, use bounded retries with an appropriate alternative
source, tool or resume strategy within existing permissions. Stop the old writer
and confirm its exit before starting a replacement. Verify the downloaded artifact
or installed version before reporting success.

The returned `session_id` identifies the watcher for `background` and `/jobs`;
metadata includes `monitor: true`. The CLI marks incomplete monitor output
with `[partial output]`. Check `/jobs <id>` for observed omitted events, gaps
and line truncations (`monitor_loss` in the noninteractive report).
Watchers do not hold the final answer, and
other jobs ending does not stop them. Stop explicitly, let the deadline expire,
or close the session/runtime. Cancelling the creating turn also stops its watch.
Watcher exit/failure/timeout produces an `ended` observation. Inspect status/stderr
and renew before waiting again if relevant work still needs monitoring; stop
obsolete watches after completion. Renewal is an ordinary authorized tool call;
deadlines do not silently become unlimited.
Partial lines are buffered until newline or exit. Each line is limited to 4096
bytes without splitting UTF-8. Each watcher queues at most 16 events, and each
collection delivers at most 16. Overflow evicts the oldest records, retaining the
latest observations and the final `ended` record. `omitted_events` on the first
delivered record counts that watcher's evictions since its previous collection;
`output_gap` reports omitted process output. Inspect retained stdout/stderr when
either reports missing evidence.

## Explicit Host Execution

Under workspace and read-only access, ordinary commands run in the child OS
sandbox. `host: true` requests access to the user's host filesystem and network
for one call. The active permission policy governs that request. Full access
already runs commands on the host. Process sessions, timeouts and output limits
apply in both modes. Use `/permissions status` to inspect the effective policy.

For an authorized task requiring macOS host automation, explicit tool arguments
can be:

```json
{"command":"osascript -e 'tell application \"System Events\" to get name of first application process whose frontmost is true'","host":true,"timeout_ms":10000}
```

The initial result reports `execution_mode: "host"` or `"sandbox"`; inspect the
command's `exit_code` and stderr to determine whether it succeeded. A rejected
permission request and an OS error after a successful launch have different causes.

For AppleScript errors, distinguish Morph's sandbox from macOS privacy consent.
`sandbox_extension_issue_file ... Operation not permitted` with `-54`, or system
logs denying `appleevent-send`, identifies a sandbox restriction. `System Events`
can also reject a sandboxed sender with `-10004`, even with permissive profile
rules. `-600` can mean the application is not running or reflect a sandbox
restriction; the number alone does not establish the cause. Confirm the command,
full stderr, and relevant system logs before attributing a failure to permissions.

Host execution does not grant or reset Automation, Accessibility, or Screen
Recording permissions. If macOS reports missing privacy consent, identify the
actual responsible terminal/application and the required Privacy & Security
setting. Do not bypass a system denial or claim that changing Morph's config
grants those permissions. See the matching manual's shell/tool section for the
full contract, and check installed-version support before suggesting this option.

## MCP Connection Status

In interactive chat, `/mcp` and `/mcp list` show a compact flat overview of
server states, transports and connection errors. Use `/mcp info <server>` for
the full server name, version, protocol, capabilities and timing/error details.
`/mcp tools|resources|prompts <server>` lists complete descriptions and resource
URIs with wrapping. These views reflow when resized and need no new settings.
Click the footer MCP status to open the floating connection panel. It remains
above the conversation when sessions are created or switched and while replies
stream. Scroll inside the panel to browse servers; **Esc** or a click outside
closes it while preserving the editable draft and caret.

## Interactive Command Lists

Type `/per` and press **Tab** to fill in `/permissions` with a trailing space.
Press **Tab** again to switch to `/perms`. Matches cycle alphabetically in the
composer until you edit the text or move the cursor. **Enter** runs the command.
Tab completion applies only at the end of the command name, before arguments.

Command results share a two-column inset below the submitted command. Full detail
fields reflow on resize. `/ext list` and `/skill list` use status circles beside
names and descriptions without repeating enabled/disabled or skill state words.
The name column grows for long names when the terminal has space for a description;
descriptions move below names only when space is insufficient.
`/ext info <name>` and `/skill info <name>` show the full status.

Type `$` in a Chat draft to list skills and a prefix to filter by name.
Use Up/Down to move and Enter or Tab to insert a match. In the CLI, the
list opens inside the input box above the draft. Esc closes it and keeps the
draft. In Web Chat you can also click a match.
`$name` loads instructions only
for the submitted turn. To disable model-initiated activation, place the
following in the skill's `agents/morph.yaml` and restart Morph.

```yaml
policy:
  allow_implicit_invocation: false
```

See `*morph-skills*` in morph.txt for discovery and session activation.
No configuration is required.

## Terminal Input Diagnostics

The composer's prompt marker is decorative and does not take keyboard focus.
Shift+Tab can leave the editor to reach tool output links; Enter toggles a focused
link. Wrapped input keeps the same two-column inset as its first line.

Press **F12**, **5** (Terminal), then **i** for the input self-test. Check committed
Chinese/Emoji text, modified keys and repeat/release, multiline paste, click/drag,
vertical/horizontal mouse or trackpad scrolling, focus changes and window resize.
**Esc** finishes the test; **F12** closes it and restores the draft and caret.
Test input stays in the diagnostic preview and does not edit the draft.

On iTerm2, also test longer candidate phrases, Space/Enter/arrow-key commits
and Option-composed characters. Committed text is inserted once, including
when its report names a navigation key. From a read-only pane, that text moves
to the composer without executing history navigation or inserting a literal space.

The Terminal overview separates confirmed/observed evidence, explicit unsupported
replies and unverified capabilities. Press **d** for reply details, app-disabled
features and `Requested` input modes. Environment defaults do not establish support;
requesting a mode does not prove the terminal enabled it. A missing
event means untested or not forwarded, not necessarily broken hardware. SGR reports
cannot distinguish a mouse from a trackpad or identify gestures and momentum.

For Chinese text that fails to appear after confirming an IME candidate, compare
with `NT_DISABLE_KITTY_KEYBOARD=1 morph` (preserving any `-c`/`-w` arguments).
The switch disables requests for Kitty keyboard enhancements while retaining
UTF-8/legacy decoding. It does not change terminal preferences or reset an outer
program's keyboard mode. Empty or `0` leaves enhancement requests enabled.
For missing scrolling, check terminal mouse/wheel reporting and multiplexer
forwarding. Clipboard, image output and glyph appearance still need manual checks.

## Diagnose Before Changing Settings

- Missing model/key: check the section for the failing workload, the active `-c`
  path, and whether its environment variable was exported before launch.
- HTTP 400 mentioning `reasoning_content`: inspect the adapter and thinking setup,
  then the installed version and error detail. This is a protocol failure, not a
  reason to increase retries, edit the session database, or invent missing reasoning.
- A changed config needs a restart. `config_validate` checks the active file,
  another file selected by `path`, or complete TOML supplied as `content`. It is
  read-only and does not hot-reload settings, write backups, or terminate Morph.

## Concurrency diagnostics

Source builds apply the pinned nbase process-group race fix. This prevents
intermittent helper startup failures from competing parent/child group setup.
The child owns group creation and signals readiness before its handle is published.

For a source checkout, `cmake --build build --target check-concurrency` runs
isolated concurrency regressions with deadlines and retains logs and timeout
thread stacks beneath `build/concurrency/`. A successful run covers only the
selected executed cases. Missing tools, empty filters, skipped cases and reported
races or lock errors must not be described as passing validation.

`ENABLE_TSAN=ON`, `ENABLE_HELGRIND_TESTS=ON` (Linux) and
`MORPH_TEST_TIMEOUT_SECONDS` are CMake options. They are not runtime TOML keys;
ASan and TSan require separate build directories. Helgrind checks lock order
and pthread misuse; its race reports are deferred to TSan. Sandbox subprocess
cases unsupported by Valgrind remain covered by native and TSan runs.
In a source checkout, see `docs/concurrency-checks.md` for the exact commands,
scope, tool limitations and artifact interpretation. Stack capture may require
debugger permissions; a capture failure remains visible in the diagnostic file.

## File preview wrapping

Plain-text file previews (including .org) wrap to the available width, including
Chinese text. Syntax-highlighted code and Markdown source preserve long lines;
use horizontal scrolling to see their right edge.
This behavior requires no configuration.

## FastCGI Web adapter

Read `*morph-fastcgi*` in `morph-fastcgi.txt`, beside `morph.txt`; resolve the
manual relative to the activated skill as described in [the skill](../SKILL.md).
The source `src/sapi/fastcgi/README.md` documents the full API and deployment.
Build with `-DBUILD_FASTCGI=ON`, libfcgi and libuv ≥ 1.44.
Set `MORPH_FCGI_CONFIG` to the model/tool config;
credentials belong in `api_key_env` environment variables.

FastCGI startup inherits `[permissions]` from that configuration. Auto is
`access="workspace"`, `approval="on_request"`, `reviewer="model"`; restart the
service after changing it. Sessions with no saved policy inherit this startup
default; explicit saved session policies take precedence. The reviewer uses an
isolated text client or optional `[model.approval]`. Deferred decisions can still
request a human; Auto does not imply automatic approval of every operation.

`MORPH_FCGI_DB` (default `/var/lib/morph/web.db`) is an independent ORM Web store,
never the CLI/core database. `[database]` PostgreSQL settings apply to this Web
store. Runtime owns isolated per-user SQLite stores and workspaces under
`MORPH_FCGI_RUNTIME_DIR` (default `<MORPH_FCGI_DB>.runtime`). The adapter creates a
private config snapshot selecting SQLite; it does not edit the original config.
Keep the Web runtime outside a source checkout (for example in
`~/.morph/web/runtime`) to avoid inheriting its Git context and project guidance.
For an existing installation, follow `*morph-web-maintenance*` in
`morph-fastcgi.txt` and the accompanying `web-maintenance.md`. Verify that
the session workdir and its existing `memory_scopes.project` binding move
together and that a previously bound session can complete a new turn.

For Web account setup, usernames contain 3–63 ASCII letters, digits, `_`, `-`
or `.`; passwords need 8–255 UTF-8 bytes. The form checks the rules and
shows server explanations instead of only generic error codes.
The browser tab title is **Morph Workspace**.
Signed-out visitors see the public homepage at `/`. **Sign in** and **Open
workspace** open the existing account form at `/signin`. Protected conversation
links request sign-in without replacing their destination. The account form
uses the bundled Morph logo and retains installation and invitation signup.
Clicking the Morph icon or wordmark returns signed-out visitors to `/` and
signed-in users to `/workspace`. This workspace homepage does not redirect to
an existing conversation; the signed-in `/` entry still restores the latest one.
Brand navigation also closes an open mobile conversation sidebar.
Its information hint explains that the browser remembers sign-in: the raw token
is kept in `localStorage`, while its hash, identity and expiry stay in the Web
database and are validated by the server.

Click your username at the bottom of the sidebar to open Settings (/settings).
Language follows the browser by default. Open the Language menu and use the
arrow keys and Enter or click an option. Choose English, Simplified Chinese or
Traditional Chinese to override it in this browser (localStorage morph_locale).
Follow browser clears the override. The interface and known tool labels switch
immediately. Messages, model replies and technical identifiers keep their
original text. This preference does not change the model or server configuration.

The light theme shares semantic colors across the homepage and workspace:
off-white pages, white inputs/popovers, mist-gray sidebar/code blocks, and deep
teal primary actions, selected conversations and keyboard focus. Errors and
warnings include text or icons as well as color. The sidebar theme control
continues to support the existing dark theme. Conversation, agent, Canvas and
Files panels share a title style. Canvas toolbar actions adapt to panel width,
and compact buttons have larger targets on coarse pointers. Forms, menus and
dialogs share focus and disabled states. Destructive actions use contrasting
label colors in both themes.

The first installation creates an `admin`; ordinary registration always creates
`user` and requires an invitation. `/admin` manages account roles/status and
invitation batches. Both the page and every management API require an enabled
administrator. Role changes apply to existing tokens on their next request;
disabling deletes tokens and SSE revalidates within 15 seconds. Re-enabling
requires a new sign-in. The final enabled admin is protected by ORM transactions.
Already accepted work is not automatically undone by disabling an account.

`/admin` opens **Usage**: input/output/total tokens and per-user counts,
including administrators and disabled accounts. **Refresh usage** reloads them;
the visible page refreshes every 30 seconds. Input includes cached tokens once.
The default date range is the last 30 UTC days; presets include 7 days, this
month and all time. Custom ranges allow up to 366 inclusive days. The daily
input/output trend supports hover and a keyboard date slider. The annual
GitHub-style activity heatmap shows one square per UTC day with exact counts on
hover/focus; clicking a day filters totals, trend and user rows. Arrow keys move
by day/week. Selecting a year filters to that calendar year, through today when
current. All-time totals remain lifetime counts; charts show the selected year.
Totals include all accounts independently of pagination. The administrator-only
`GET /api/admin/usage?limit=50&offset=0` accepts limits 1–200; counts are exact
decimal strings, with `totals`, user `items`, `complete`, `unavailable_users`,
`user_count`, `as_of` and pagination metadata. Unavailable rows have `usage: null`.
Optional `from`/`until` use inclusive/exclusive UTC-midnight Unix seconds, supplied
together, at most 366 days. `year` is 1970–2100 (current UTC year by default).
Responses add `daily`, `activity`, `year` and `timezone: "UTC"`; day entries have
`date` and `usage`. Missing days are filled with zero, including leap days.
Malformed, duplicated or incomplete filters return 400. Per-user totals and
daily groups share a read-only transaction snapshot.
Figures use a read-only ORM projection of `credit_events` in isolated per-user
SQLite stores, including all recorded kinds/actors and deleted-session usage.
No runtime initialization, SSE replay, core writes or schema changes are needed.
Active responses appear when saved; the ledger cannot recover unrecorded usage.
Accounts with no runtime directory show zero; missing/unreadable existing ledgers
and reads exceeding the ten-second budget are marked unavailable, with partial
totals explicitly labeled. Other core persistence remains runtime-owned.

Invitations support 1–100 codes per batch, 1–1000 uses per code, expiry (default
seven days; null means none), and a note (120 UTF-8 bytes). Full codes appear once;
only hashes/hints are stored. Active/disabled/used/expired states and registration
history are available in the panel. Registration, quota initialization and code
consumption share an ORM transaction; failures do not consume invitations.
`MORPH_FCGI_ALLOW_SIGNUP=0` closes registration; otherwise invitations are required.
Legacy `MORPH_FCGI_SIGNUP_CODE` no longer authorizes signup. Wallets, recharge and
credit enforcement are deferred and are not enabled by this change.

Outputs live in `MORPH_FCGI_OUTPUT_DIR/<user-id>/`, with parent default
`~/.morph/output/fastcgi`. Login tokens are hashed and stored through ORM.

FastCGI uses public runtime clients for sessions, history, model selection,
turns and interactions. The Web New chat action lets runtime generate a unique
session name and initially displays it as New chat, so repeated creation supports
multiple conversations. Automatically named Web sessions reuse the runtime's existing
background model-summary title job on the first accepted task. Runtime owns the
configured text-model call, deadline, billing, cancellation and persistent name;
FastCGI does not truncate messages or run another naming engine. Titles use the
user's language and shared 36-character limit. Canvas passes creative intent
separately from reference IDs and execution instructions; history retains the
original message. Metadata refreshes on runtime naming completion. Existing Web
titles remain readable until the next task supplies a core model title. Failed
naming leaves the current display intact and may retry on a later task. Explicit
and already generated names remain unchanged. Histories stay separate; turns in
different sessions run concurrently within quota. Explicit API names must be
unique; duplicate names return 409.
The header pencil renames a conversation through the existing session update API;
failed saves keep the proposed name for retry.

Conversation (including agent feeds), Canvas and Files top bars share one fixed
60-CSS-pixel `PanelHeader` with matching padding, alignment and bottom borders.
Long titles truncate instead of wrapping; title-edit failures appear below the
bar without changing its height. This uses no configuration key.
On compact canvases, batch run and sharing remain available in Canvas options;
Create, Finals and Close stay on the single-row top bar.

To edit a video on your own canvas, select a video or image and choose
Create edit. Shift-click more card headers in playback order before opening
the editor. It covers the board and its toolbar while Chat stays available.
The editor follows the Morph theme. Click the top-right × or press Esc
in the editor to return to the canvas. Unsaved edits require confirmation.
Hiding the canvas pauses playback and keeps unsaved edits while you stay
in the conversation.
Completed generation cards use their current result. Visuals
join the main track in sequence. Images start at three seconds each.
Selected audio starts on the voice track at zero. The timeline uses 25 fps.

Search the media grid or switch to a list. Import adds a local file to
this conversation. Click an asset to insert it or drag it to a track.
Show empty tracks reveals spare overlay, voice, sound effects and music
tracks. The main video's original audio stays attached to its clips.
Track mute and subtitle visibility affect export. Preview mute only
affects listening in the editor.

Drag the divider above the timeline to adjust its height. Drag clip
edges to trim. Select a clip and press S at the playhead to split.
Space toggles playback and the arrow keys step through frames. Times
show minutes, seconds and frames. Add caption inserts editable text at
the next free position. Use Subtitles to find a caption and jump to it.
Select a clip to adjust timing, transform, color, volume and opacity
where supported. On narrow canvases use Media and Properties to toggle
the side panels. Frame size sets the output dimensions.

Save project (Ctrl/Command-S) adds a .morph-cut.json card. Click Open edit
to resume. Saving again updates that card. Keep the referenced files in
the conversation. The project contains editing instructions and references
to the original media. Use in message can attach the saved project to Chat.
Export MP4 renders locally in a browser with WebGL 2 and WebCodecs support
and adds a separate video card. You can also download the last export
before closing. Save the project separately to retain editable tracks.
Editing and exporting do not send generation requests.

To use several references for one output, Shift-click card headers or drag
a selection from empty canvas. Select two or more unlocked notes, files or
generation cards outside the active workflow. In your own canvas, choose
Generate with references and pick image, video, text or audio. This opens
one new draft with every selected card connected. You can also drag the +
on the right of the selection onto an existing step or to empty canvas.
Review the inputs, prompt and model limits before choosing Generate.
If the model accepts fewer references, remove some or change the model.

Choose Create and type in the floating bar. Use + to add references.
For a multi-card brief, choose Generate with references, then Create with
Morph. Click the up arrow or press Enter to send to this Chat. Shift-Enter
adds a line.
A rejected submission keeps the draft. Specify the outputs and quantities
you want. Create asks Chat to infer missing details from your brief, the
conversation and the canvas while keeping the work within your goal.
If one output should use another as a reference, say which one to use.
A shared theme alone does not require a connection. Check the arrows to
see which cards supply inputs to others.
Chat adds one card per task or requested alternative and queues them together.
It can handle a single output directly or assign ready tasks to workers.
Each task waits for its required inputs. Independent tasks can run in
parallel. Cards show the same progress as Generate and keep their results.
Open the arrow beside Create for AI creation, a blank image, video, audio
or text card, or Workflow templates. Choosing a blank card brings it into
view and focuses its floating editor without starting a run. Add offers
uploads, Session files, HTML cards, notes and frames.

Select one editable card and choose Rename on its floating toolbar. For a
generation or file card, you can also edit the name at the top of Properties.
Press Enter to save or Escape to cancel. Renaming a card keeps its connections,
results and original files. The new name appears in both Canvas and Chat
reference searches.

In Create, the floating generation editor or the Properties prompt, type @
and part of a card name or ID. Click a match or use Up/Down and Enter or Tab.
Escape dismisses the list. Picking a card inserts @name and adds it to the
references or connects it as an input. Picking it again reuses that input.
Only eligible notes, files and generation cards on this canvas appear.
The inserted name is prompt text. Use the reference's X or disconnect the
input to remove the connection. Renaming the source keeps earlier wording.

Click an editable generation card or press Enter on its header to reopen
the editor. It stays at screen size as you zoom. Use + to connect existing
cards. Image and video thumbnails use a center crop to fill each square.
Hover over a reference to see the full frame or read the text without leaving
the editor. Move into the card to play a video, scroll through
a note or enlarge the preview. Both sizes render read-only Markdown, including
headings, lists and tables. Links show their text and embedded images show
their alt text without loading the image. Text generation references show the
selected version's text. If only a prompt is available, the card labels it as
a prompt.
Escape closes the enlarged view first, then the preview. On a touch screen,
tap to preview and tap the same reference again to locate its source.
Click a thumbnail to locate its source or use its X to disconnect it.
To reorder inputs in an editable generation draft, drag a thumbnail onto
another, focus it and use the arrow keys, or click its number and choose
Move earlier or Move later. The numbers show positions across all inputs.
Properties uses the same order. Reordering keeps the original cards and
prior versions. It marks affected completed results and their dependents
as stale without starting a new run.
Choose Generation settings beside the model for output options. Enter adds
a line. Click the up arrow or press Control/Command-Enter to generate through
Chat. Revise uses the selected version. To preview media, use the corner
preview button or the play button on a video.
Expand opens a larger writing area. Escape first returns an expanded editor
to its usual size. Close it with Escape, the close button or a click on empty
canvas. The prompt and settings stay on the card.

For an output-specific form, choose Generation settings in the floating
creation bar and select Generate image, video, audio or text.
This uses existing Chat permissions and agent limits. Use **Add references** for uploads, session files or existing cards. Dropping files
and pasting files into the prompt also work. The open form keeps its draft and
combines the successful uploads with earlier selections. Removing a reference
leaves the source card intact. Input lists identify generation cards by title
or the beginning of their prompt. Check the output summary beside **Creative
settings**. **Model default** follows the model's recommended size or video
length. Choose **Generate** or press Ctrl/Cmd+Enter in the prompt after
uploads finish and reference counts are valid.


**Linked length and aspect ratio**

When creating video, length follows the primary video or, without video,
the primary audio. Aspect ratio follows video first, then image. For image
creation a reference image selects a matching supported format. Within each
type a Subject wins, then the first connected card. The link icon marks a
live choice. Use the length or aspect menu to follow another input, set a
fixed value or use Model default. Follow reference restores automatic selection.
Video resolution stays independent. Replacing a linked input or selecting
another result updates the next run. Video model changes keep manual choices.
Output type changes reset them.

Canvas reads local media with ffprobe. It rounds output length to the nearest
whole second (11.96s becomes 12s). Image output sizes must match within
3 percent. Video follows the nearest supported ratio or the model default
when no ratios are listed. A 2:3 cover maps to 3:4 when available. Choose
9:16 explicitly for a vertical short. The source stays unchanged. Input clips use their actual
lengths. Each clip and each type's total must fit even with a shorter output.
For an oversized video, open Trim a copy, set start and length in seconds,
then choose Use trimmed copy. Local FFmpeg replaces only this reference.
The original stays on the board. Recheck the result before Generate.
Canvas checks saved inputs before starting Chat and checks again when a step
uses newly generated inputs. It never shortens an input automatically.

The first view fits the board up to 100%. The browser remembers zoom and
pan separately for each conversation. These preferences stay local and do
not change the shared board. Adding, duplicating and editing cards preserve
the view. Search and reference links pan only as needed, keeping the current zoom.
Tidy layout can zoom out to contain the board. Use Fit all or Fit selection
to deliberately refit the view, including zooming in on small boards.

A two-finger pan continues across cards, controls and connections. Start a
fresh scroll inside overflowing content to scroll that area. Pinch over the
canvas or use Control/Command-scroll to zoom at the pointer. With canvas focus,
Control/Command plus + or - steps through zoom levels and Control/Command-0
resets to 100%. Plain 0 fits the board. Focus outside the canvas to use browser
zoom shortcuts. Canvas contains horizontal overscroll to
reduce accidental browser history navigation.

During preview and submission the server checks dependencies in order. It marks
a completed input as reused when its fingerprint still matches, its result is
available and its own dependencies are reusable. Explicit targets always run.
Chat skips reused steps and rechecks them at dispatch. The runtime binds each
worker to its step, supplies its references and saves the verified media or
complete final text. This internal handoff requires no separate approval.
Generation tools still follow normal permissions. Before the first variant
starts, pending media steps can pick up validated format and duration edits.
A change to the prompt, model or connections requires a new run. Wait for
the named dependency on canvas_dependency_pending. A revision conflict requires a fresh
inspection of the board.

The floating workflow bar shows the current activity and elapsed time in
this view, including queue time. Multi-step progress counts completed steps.
On wide canvases the bar stays at the top right even when other alerts appear.
On narrow canvases alerts stack below it. Expand the bar to see each step's
status and any explanation indented below its name. When only
one step fails without its own reason, its row shows the run error. Shared
errors appear once above the steps. Click a step name or its explanation to
close the details, leave branch focus and select the card. The view centers
the card at the current zoom, keeping the title visible on oversized cards.
Answer questions and review approvals in Chat. On narrow screens, use Close
canvas to return to Chat. Success clears after three seconds.
Failed runs keep their details and offer a retry for eligible unfinished steps.

Video inputs and results fit the source aspect ratio once known. Resize the
card to scale the preview proportionally without cropping. Connections follow
the displayed card bounds. Videos show a play symbol and, when known, duration.
Click the cover to open the preview. In Chat, click the video thumbnail or Preview to
expand the player without autoplay. If no cover is available, the play symbol
still identifies the video.

Choose Properties on the selection toolbar to edit a step or manage inputs,
versions and other settings in the inspector. When a pane
narrows the canvas, the view pans just enough to keep a single visible card
and its resize handle in view if they fit. This preserves zoom and card
coordinates and waits for any active drag to finish. Click an input
preview to locate its source. Drag a generation input by its handle or focus
the handle and use the arrow keys to reorder it. Expand the role and strength
summary for creative guidance, or Media limits for model constraints.
Check the linked duration and aspect ratio before generating. The footer
uses the same Chat workflow and permissions as the card. Use the result
strip to switch versions and open Review to compare or mark a final result.

Select existing cards and right-click, or drag a connection to empty space.
For dubbing, drag the sound source onto the video and choose Replace audio.
In the floating editor, check Picture and Audio, use Swap for two videos,
then click Process. Click the card to reopen its inputs and timing controls.
Local FFmpeg tasks can also mix sound, add a separate track, extract audio or a
frame, trim, convert or join two videos. They use no model. Originals stay
intact. Run tasks individually, using the selected results of upstream cards.
Missing results must be produced separately. Repeating a task keeps versions.
Stopping a local request stops waiting. A file may still appear in Files.

In Extract frame or Trim video, the owner can preview the connected file or
selected video version in the floating editor and in Properties. Drag on the
thumbnail strip or focus a handle and use the arrow keys. Extract frame
also lets you pause playback and use Previous frame and Next frame when the
average frame rate is known. Frame numbers and steps are approximate for
variable-rate sources. Choose Extract current frame to save a PNG.
For Trim video, drag the two handles, use Preview selected clip to check
the range, then choose Save clip to produce an MP4. Select 1 to 360 seconds.
Playback starts muted. Use the seconds fields for manual timing, including
when the browser cannot preview the video. Previewing never runs FFmpeg
processing or sends a prompt.

Choose Ask Agent to open the floating editor with the selected inputs.
Type instructions, then click the up arrow or press Control/Command-Enter
to run the task. Open About agent tasks beside the input count to review
how the owning Chat handles tools and approvals. Batch generation skips
task execution.

Chat shows your instructions once and links to each input card, including
when you reopen the conversation. Links to generated results preserve the
version used for the task. The model also receives the source text and
execution guidance. Chat omits both from the message bubble.

The Agent task card shows activity and then the reply in one scrolling
area. Stop, version history and the final flag stay on the card. Click the
card or press Enter on its header to edit the instructions or run again.
Turn artifacts can appear as file cards. For other files use the links in
Chat.

Text, image, video and audio cards show elapsed time in the current view,
including queue time. Reopening the view resets the clock. Queued cards stay
still. When generation starts, a scan line crosses the icon once and a soft
light sweeps across the card once. Regeneration keeps the previous result
visible and shows only the light sweep. Reduced motion and forced colors
disable these effects. The timer and workflow progress keep updating after
the effects end.
Each generation card keeps its result, status and active **Stop** control on
the board. Generation errors appear only in workflow details. Expand the
workflow bar and click the affected step to locate its card. If a result
cannot be verified, check existing assets before trying again.
The chevron opens or closes the floating editor without stopping work.
On a Video depth card, use it to change the video, resolution or time range.
Image and video card heights follow the media aspect ratio. Switching versions
updates card bounds and connections.
Connections select facing left/right or top/bottom edges from displayed positions,
updating during moving/resizing while preserving dependency direction. PNG/SVG/PDF
exports share this geometry. On each edge, incoming lines share one input
and outgoing lines share one output. A lone port is centered. If both are
present, the input sits above or to the left of the output. The input arrow
shrinks to fit the smallest gap. Below 8 canvas units the lines remain visible
without an arrowhead. Each connection can still be selected separately.
For locked cards and shared views, select the card and use Properties
to inspect its inputs and settings. Editing follows board permissions and
card locks. Click an input to locate its source. Hidden results lead to
their owning generation card.
Tidy layout uses Dagre dependency layers and crossing reduction for the whole
board or selection. It preserves groups, skips locked/running groups, respects
measured image heights and forms one undo step. Browser computation uses a worker;
edits made during calculation reject stale layout results. Selecting a card
dims unrelated connections.
**Find card** searches names, IDs, note text and generation directions/results;
choosing a result selects its card and pans if needed. **Focus selected branch** shows upstream
inputs and downstream results plus containing frames, excluding sibling branches
through a shared ancestor. **Show entire canvas** clears this view-only filter;
saved data, export scope and execution scope remain unchanged. Connection arrows
show direction. Click a line, or focus it and press Enter/Space, to inspect its
endpoints, role and intent strength; endpoint names navigate to their cards.
Disconnect respects viewer permissions, endpoint locks and active planned steps.
Escape closes the details without editing the graph.
Image and video resize handles scale width proportionally. These local measurements and
folding do not save transient state or change stored positions/widths.
Errors and the active **Stop** remain visible;
version review and **Generate** stay accessible from the compact row.
Canvas buttons, notes, menus, properties and creation forms use compact text and
spacing, smaller corners and tighter padding. The floating selection toolbar
follows the selected card, frame or combined bounds at a fixed screen size.
It sits 12 pixels above when possible, shifts below near the top edge,
uses free space at the side for tall selections and
hides while dragging or when the selection is offscreen. Only multiple cards
show a count. Use **More selection actions** → **Remove from canvas** to keep
source files. Narrow canvases use a single row of labeled icons. Coarse-pointer
controls keep larger hit targets. No new configuration key is required.
Revise includes the selected previous file/text alongside connected references;
Generate again uses the original references. Outputs stay as versions of their
step, with source prompts and explicit current/final choices. The compact Versions
review preserves image proportions and scrolls long text; **X** or Escape closes
it without starting canvas selection or dragging. Current selection
invalidates downstream completed steps; later generation preserves final choices.
**Finals** offers original-file preview/download, text copy and use-in-message.
Text results render Markdown in creation cards, version comparisons and Finals,
using the shared sanitized Web renderer for headings, emphasis, lists, tables and
fenced code. Long content scrolls within previews. Copying, saved version text,
JSON and downstream model inputs retain the original Markdown source.
Click a note body to read Markdown at normal size regardless of canvas zoom.
Scroll inside the viewer. **Copy text** copies the source, including on locked
notes or shared read-only canvases. **Edit note** opens the source in the viewer.
Click an empty note or double-click its header to edit in place. Changes autosave.
Escape or Cmd/Ctrl+Enter ends editing. **Expand** and **Collapse** resize the
viewer. Reduced motion skips opening and resizing animations. While reading,
Escape collapses an expanded viewer or closes it at normal size.
Select cards and press **Cmd/Ctrl+C**, then **Cmd/Ctrl+V** in the same canvas or
another session/tab on this Morph service. Right-click offers **Copy**, **Copy
with upstream workflow** and **Paste**. Native text selection and input editing
retain ordinary clipboard behavior. Layout, groups, internal connections,
Markdown and retained versions survive with new IDs. Unselected upstream inputs
become fixed current-result references; copy the upstream workflow for executable
dependencies or unfinished inputs. Media bytes are copied into the destination
owner's workspace and survive source deletion. Shared source access is checked
again; only exact shared file cards may transfer. Viewers can copy; editors can
paste text-only fragments, while new media requires the conversation owner.
Paste uses the pointer or viewport center, offsets repeated pastes, selects new
cards and supports one Undo for the entire layout change. Uploaded bytes remain
after Undo. Failed/changed/missing media leaves the layout unchanged. Limits:
8 MiB clipboard metadata, 64 MiB per file, 128 MiB per transfer and existing board
capacity. Browser menu clipboard permissions can require using the shortcuts.
Generation copies clear running turn ownership and execute only through the
destination Chat when explicitly run. No configuration key is added.
Missing files remain visibly unavailable. Shared viewers compare without edits;
editors may choose current/final, while only owners run models in the conversation
view where approvals are visible. Full-canvas owner views link back to chat.

Version metadata and final choices autosave in the existing version-1 layout.
Legacy output IDs/provenance are grouped without rewriting old boards on open;
exact artifact/root/path aliases display once, while distinct paths are preserved.
Ordinary chat artifacts stay in Files by default; **Follow results** must be
explicitly enabled (`autoCollect: true`). Workflow outputs always become versions.
There is no new TOML setting. Limits are 300 visible objects, 3,000 file records, 8 MiB JSON and 300 versions
per step; rejected layout changes leave completed files in the conversation.

After upgrading, refresh existing browser tabs before editing versioned steps.
The server rejects outdated clients that omit retained version arrays, preventing
silent history loss. Current clients use an explicit empty array for a deliberate
history reset (including undo); deleting a step remains an explicit board edit.

Files, notes, generation nodes and frames share one card component: the same
32-pixel world-space title bar, 12-pixel title text, type icons, hover titles,
contextual drag grips and selection outlines. Drag an unlocked card by its title
bar without selecting it first or pausing before release. Drag the lower-right diagonal
double arrow to resize a selected, unlocked card. Frames have edge and corner handles. Images omit redundant badges.
### HTML cards

Choose **Add → HTML card** on your conversation canvas to select an HTML page
from the conversation, upload a file, or paste source and choose **Add to canvas**.
Pasted source is uploaded as `page.html`. You can also drag an HTML file from
Files. To keep local images, CSS and scripts, select the original page with
relative dependencies in its folder or below it. For uploads or pasted source,
use a self-contained page. External network assets and dynamic requests are
blocked. The page limit is 8 MiB, with up to 64 dependencies of 8 MiB each
and 32 MiB combined, counting repeated references.

Click a trusted page or **Interact** to enable sandboxed scripts. **Stop
interacting** returns to the static preview. **Expand** starts a fresh interactive
view. **Refresh** reloads the page and dependencies. Use **Open file** for
**Source** and **Download**. Markdown notes stay as notes.
See `*morph-web-canvas-html*` in `morph-fastcgi.txt`.

### File cards and canvas controls

Click a file card (or **Open file** on HTML cards) to open Files on the right, including
full-canvas views. Owners retain normal browsing/actions; shared viewers/editors
see only board references through exact-card reads. Shared HTML/Markdown shows
source without fetching other files. Revocation clears open shared previews.
Closing Files preserves the board and message draft.
Drag with the right mouse button on the board or a card to pan without
changing the selection or moving cards. Moving at least four screen pixels
starts a pan, even if you return to the starting point. Release without
dragging to open the menu at the original position.
Right-click cards for selection commands or empty space to create at that world
position, undo/redo, arrange or fit. Choose **Duplicate** on the selection
toolbar or press Control/Command-D. Copies stay nearby and retain inputs.
Below 760 pixels of canvas width, look for the overlapping squares icon.
Arrow/Home/End/Enter/Escape
navigation and Shift-F10/Menu-key opening are supported.
Shift-right-click and text editors keep the browser menu. Viewer mutations stay
disabled. In the compact header, **Create** offers blank generation cards and
**Workflow templates**. **Add** offers uploads, session files, HTML cards, notes and frames.
Selection commands appear on selection, with grouping/lock/alignment in **More
selection actions**. Dragging a frame or moving it with arrow keys carries its
unlocked members and fully enclosed ungrouped cards. Partial overlap alone does
not count. Resize a selected frame by any edge or corner without moving its
contents. Drag cards by their headers. The smallest visible unlocked frame
under each card center highlights. Release to join that frame or transfer from
another frame. Drop outside all frames to ungroup. Undo restores position and
membership together. Moving a frame preserves existing groups. **Group in frame**
creates a new frame around the selection. Properties open beside the board or as a dismissible bottom
sheet on narrow layouts. Prompt hints follow the output type. Use the editor's
**+** or the **Inputs** section of **Properties** to connect references.
Drag an output (+) onto a step, or release it
on empty space to create a linked step. Multi-selection connects multiple inputs.
Select a line to reconnect an endpoint or insert a step. Linking never runs a
model. Double-click empty space for creation. Control/Command-G groups, adding
Shift ungroups, F fits, Alt/Option-drag copies. With grid Snap off, edge and
center guides assist alignment. Drag the minimap to navigate.

**Layout** on a frame or **Tools** on selected cards offers horizontal, vertical,
grid and numbered storyboard layouts. Fit content and explicit layout commands
adopt fully enclosed ungrouped cards. Drag onto a sibling to reorder. Switch
to Free layout for manual positioning. Collapse keeps members intact. Viewers
see expanded frames. Use unlocked cards without nested frames for packing.
Owners can split one image into PNG tiles or merge multiple current images
into a 2K/4K PNG with optional shot numbers. The browser processes up to 6 × 6
tiles and 32 megapixels per input. Uploaded files survive undo or partial failure.
**Canvas options** contains view settings,
follow-results, tidy layout, imports/exports and narrow-screen undo/redo.
**Run selected** recursively includes generation steps inside selected frames.
Selecting only a note/file or an empty frame disables the primary Run instead of
expanding to the whole board. With no selection, Run targets all generation steps. Its menu
lists target cards and connected dependencies; only matching completed inputs are
reused by Chat. **Run entire workflow** remains an explicit command.

The header's **Canvas** opens a persistent creative board with notes/files,
frames/groups, locks, snap/alignment, minimap, pan/zoom, selection and undo.
The teal icon with a filled pane indicates saved items in this conversation.
Hover to check whether the canvas is empty. The button background shows if
the panel is open. The server updates the icon after each successful save.
Zoom buttons choose the next fixed level: 15%, 25%, 50%, 100%, 200% or 300%.
Edit the percentage and press **Enter** or move focus away to apply; **Escape**
cancels. Decimal values and an optional % sign are accepted. Values are bounded
to 15%-300%; invalid or empty input restores the current value. Button and
numeric zoom keep the viewport center fixed; **Fit all** and cursor-centered
Control/Command-scroll remain available.
Session files, uploads/drop/paste and file actions add references. **Use in
message** expands frames and resolves the exact current generation version's
file or original Markdown. It appends reference-only node/version/file identity,
preserving the existing draft, quote and attachments without sending. This does
not authorize edits to the referenced cards. Missing results, empty frames and
the 16-deduplicated-file limit reject the selection atomically. **Follow
results** collects new artifacts with available prompt/parent/turn provenance.
**Create variant step** retains earlier files. JSON import merges fresh IDs;
PNG/SVG/PDF share measured card/connection geometry with selection export.
Raster output supports 1×/2×/4× within 8192 px/32 megapixels; PDF can use one page
per frame (300 pages/128 MiB). ZIP includes actual media and imports by validating,
uploading and rebinding files (64 MiB/file, 128 MiB media). JSON/templates grant
no access. Twenty browser templates coexist with synced personal templates across
boards/devices and templates shared with board members.

Canvas selectors use the same keyboard-accessible list for creation, review,
workflow properties, quick tools, sharing, templates and export. Lists match
the field width and may open above if space is limited below. Long lists scroll;
arrow keys, Home/End, typeahead and Escape provide keyboard access. Model choices show configured aliases or Default model; the exact
model ID and provider appear below the field. The creation panel scrolls as one
surface when needed.
Creative settings select a configured model, recognizable image format or
supported video quality/length presets, and 1–8 results (one recommended).
Audio has no picture size and labels its length as an approximate target, up to
six minutes for Seed Audio 1.5. Changing video models preserves manual choices.
Switching the creation output type preserves the result count and resets
type-specific settings. Unsupported saved parameters can be reset to recommendations, and the
server checks settings before admitting a workflow. Optional style/seed controls
are grouped separately. Each variant is its own turn; seeds increment and
require the Volcengine image adapter. Reference roles/strengths encode intent.
Configured media pricing and explicit size/duration enable a media-only cost
estimate, excluding reasoning, retries and provider adjustments. Unsupported
hard parameters fail. The image editor occupies only the image-editing work area and keeps Chat
interactive. Its tool strip offers Edit area, Annotations, Remove object, Crop,
Expand and Background. It supports image zoom/pan/Fit/100%, rectangle move/corner resize
with keyboard adjustment, adjustable Add/Subtract brushes, mask visibility and
selection undo/redo. Local editing starts with no selected region; Crop retains a selection or starts
with the full source and offers common aspect ratios and actual PNG output
dimensions (4096 px maximum). Precise percentages and configured model choices
are grouped in tool settings; unsupported capabilities require an explicit
supported model choice. The prompt and action stay in a fixed footer.
Submission keeps the editor open to project the same Chat run and retained
versions, stop that edit branch, compare the original/result and continue
editing a retained result. Closing the editor does not cancel a running turn.
No independent generation loop or version store is created.
**Annotations** is an independent toolbar tool for 1–8 numbered rectangles on one
image, each with a nonblank direction. Draw a box, click to place an adjustable
10% × 10% box, or use **Add annotation** for keyboard-friendly placement. The
region-list title selects and centers its box; focusing its direction selects the
region without moving the view. Geometry, deletion and per-region instruction
edits enter local undo/redo, with instruction edits grouped by focus. Displayed
and submitted numbers follow list order and are regenerated after deletion. Optional common direction applies
to all boxes.
Overlaps and nested regions are allowed, with a visible warning and no implicit
priority for contradictory directions; split conflicting changes when needed.
One submission creates one edit step through the existing Chat runner, one
provider request and one retained result.
Edit selected image offers rectangle/brush inpaint, local
crop, expansion with exact padding masks and background removal. It fixes the
displayed source file/version rather than connecting a dynamic parent result,
and rejects removed/changed source metadata. The preview uses one frozen source
download, with a SHA-256 digest binding the requested edit to those exact bytes.
Changed bytes reject before provider work; private source copies keep provider
input and compositing identical if the original file changes during the request.
The selected version's configured
model is retained when supported. Choose only configured catalog entries with
`supports_edit` for inpaint/expand, plus `supports_mask` for brush/expand, or `supports_background`
for removal. Unsupported inherited choices require an explicit supported model;
there is no free-text model or silent substitution. Masks require a supported
adapter; transparency requires supported PNG output. Sources remain.
Rectangle edits normalize the candidate to source dimensions once and composite
only the floor/ceil-bounded selected rectangle union. Masked edits require matching
source/mask dimensions; transparent pixels use generated content, opaque pixels retain exact
decoded source RGBA and partial alpha blends the boundary. Rectangle/masked
outputs are lossless PNGs at source dimensions, preserving protected pixels and
the protected expansion source. Capability/mask failures reject before provider calls.
Rectangle and brush-mask edits reject rotated/mirrored or malformed EXIF
orientation and instruct the user to export a normalized PNG copy first. Browser
crop/expansion already render normalized PNGs; background removal has no
region-coordinate restriction.
Numbered image steps use `operation:"inpaint"` and `settings.edits` entries
`{id,region:{x,y,width,height},label}`. IDs are consecutive strings `"1"`…`"8"`;
coordinates are percentages: x/y are 0–100, width/height are 0.001–100, and right/
bottom edges must remain within 100. Each label is nonblank and at most 2,000
UTF-16 units, matching the other text fields. The editor supplies the frozen
source dimensions and digest. A numbered step requires one source and one result;
do not combine it with a single `region` or mask input.
The eight `img_gen` inputs are `prompt` (required), `reference_images`, `regions`,
`model_key`, `size`, `seed`, `background` and `mask`. Include style in the prompt.
Canvas converts either rectangle format to 1–8 `regions` entries. Each has a
nonblank `prompt` and a `bbox` in image#1 pixels ordered left, top, width, height.
In Reference images choose additional canvas images within the selected limit in order.
Mention them as image#2, image#3, etc. Only image#1 is edited. Do not include
a mask or background override with regions. Canvas binds the source digest and
dimensions in the execution context. One provider request produces
one shared candidate, including overlaps. The source-sized PNG preserves
decoded source RGBA outside the rectangle union.

#### Reference limits

The active model and configured alternatives expose reference limits to the
agent. Both `[prompt]` modes (`append` and `replace`) retain these limits and
model-specific instructions for enabled tools. For a per-call `model_key`,
apply only that option's guidance. Web
reads the same counts and duration hints from `model_catalog.controls`.
Expand **Media limits** in Create or Inputs for the per-type counts and clip
rules. Video and audio duration totals are independent. Selected clip rules
and excess counts stay visible when collapsed. Switching models preserves
the selection. Remove excess references or choose a compatible model.
Morph checks counts before a provider request. Canvas checks actual clip
lengths. For direct tool use inspect and trim local files as needed.

| Model | Images | Videos | Audio | Combined |
| --- | ---: | ---: | ---: | ---: |
| GPT Image | 16 | 0 | 0 | 16 |
| Seedream 4.0 | 14 | 0 | 0 | 14 |
| Seedream 5.x | 10 | 0 | 0 | 10 |
| Seedance 2.0 | 9 | 3 | 3 | 15 |
| Seedance 2.5 Flash | 10 | 5 | 5 | 20 |
| Seedance 2.5 | 30 | 10 | 10 | 50 |

For a custom gateway, put overrides under `[model.video.capabilities]` or
`[model.video.<key>.capabilities]`. Each alias starts from its own model
profile. The example assumes the alias already exists.

```toml
[model.video.seedance_standard.capabilities]
max_reference_images = 6
max_reference_videos = 2
max_reference_audios = 1
max_total_references = 8
reference_video_min_seconds = 2
reference_video_max_seconds = 15
reference_video_total_seconds = 15
instructions = "Prefer continuous motion. Preserve the originals."
```

Counts are integers. Zero disables that input. Video host ceilings are
30 images, 10 videos, 10 audio references and 50 combined. Equivalent
`reference_audio_min_seconds`, `reference_audio_max_seconds` and
`reference_audio_total_seconds` set audio guidance. Durations are whole
seconds up to 86400, with zero clearing a hint. For images use
`[model.image.capabilities]` or `[model.image.<key>.capabilities]` with
`max_reference_images`, `max_total_references` (both 0–16) and `instructions`.
Keep instructions under 1024 UTF-8 bytes. The chat model receives this text,
including guidance for named alternatives. Never include secrets.

#### Image sizes and corrections

Omit `img_gen.size` to use `2k`. Volcengine accepts `2k`, `4k` or
`WIDTHxHEIGHT` with 3686400 to 16777216 total pixels. For example,
`1920x1200` is too small. Use `2560x1600` to keep the same aspect ratio
or `2816x1584` for 16:9. Other adapters have their own size rules.

If `img_gen` reports a local size error with `invalid_arguments` in the
`prepare` phase, no image request was submitted. Correct each rejected
call in the same turn and keep successful outputs. Avoid resending unchanged
arguments. Check [image timeouts](#image-timeouts) for uncertain submissions.

#### Image timeouts

Under `[model.image]` or a named image option, `connect_timeout_seconds = 30`
bounds connection setup. `idle_timeout_seconds = 300` bounds network inactivity
after connection, including silent computation. Both values must be positive.
The default `timeout_seconds = 0` removes the total request timer. Set a
positive value to cap each HTTP request, including the separate image download.
`img_gen` uses these limits instead of
`react.tool_timeout_seconds`. Cancellation and caller deadlines still apply.
The provider may have accepted a timed-out request. Do not automatically
resubmit it. Image generation has no task ID recovery. Vision QA, video and
audio use separate settings.

`img_gen` selects a configured image model with `model_key`. Depending on
the adapter, it accepts `seed`, `background` or a `mask` PNG path with
transparent pixels edited. Video/audio tools accept
`model` on their configured provider. Overrides preserve credentials/defaults.
### Depth videos

`vid_depth` is an optional local extension. Follow `exts/vid-depth/README.md`
in a source checkout, restart Morph and check `/ext info vid_depth`. The
package setup installs inference dependencies and verifies the model download.
The `device` field under `[ext.plugins.vid_depth.config]` accepts `auto` (default),
`cuda`, `mps` or `cpu`. Auto tries CUDA, then MPS, then CPU. Input is a local
file. The host checks session permission to read the file and write the output.
A typical tool request is

```json
{"video":"shot.mp4","resolution":"720p","start_time":1,"duration":5}
```

`resolution` accepts `480p` or `720p` (default). Optional `start_time` and
`duration` use seconds. On the owner's editable Canvas, select one unlocked
video and open **Depth**. Alternatively, drag one video's output to blank
space and choose **Extract video depth**. Confirm to place the linked step
at the drop point. Dismissing the settings creates nothing.
If extraction is unavailable, check that the server
has registered and enabled `vid_depth` and restart Morph after installation.
Set **Start (s)** (0–86400) and **Duration (s)**
(1–360) or leave both blank for the full source. For long clips, select a
short interval to stay within the execution timeout. **Extract depth** adds a
Video depth step and runs it through the owning Chat. Its tool request binds
the source and chosen settings without a generation model or creative prompt.
Use **Stop this branch** to cancel. Inspect the separate grayscale MP4
and connect it to a video generation step. The result has no audio. Use
a separate image and a prompt for appearance, and the depth clip for spatial
layout, camera movement and action. The shared `gpu` group defaults to host
scope and the extension declares a one-call ceiling. Local extraction needs
no video generation provider. Subsequent generation may upload the depth
clip and incur provider charges. See `*morph-vid-depth*`.

### Video references

For Seedance 2.0, check local inputs with ffprobe via `exec`. Use the requested
range or choose relevant action within the 15-second total. Use `vid_depth`
time parameters for new depth clips, or FFmpeg to trim existing clips to new
files. Verify the result and preserve reference order. Retry once after
correcting an explicit input rejection. Avoid duplicated submissions when
the previous job was accepted or its status is unclear. Claimed Canvas steps
require exact paths. Rebind any replacement clip before a new run.

Under `[model.video]`, `poll_interval_seconds = 5` sets the normal poll delay.
`poll_idle_timeout_seconds = 180` bounds time without a valid queued or running
status (zero selects 180). Each query has a 30-second cap and failed queries
back off. Delays are limited to half the idle window. `poll_timeout_seconds = 0`
disables the total polling cap. Positive values cap each polling session.
Caller deadlines and cancellation remain effective. After a restart or loss of
contact, use `vid_gen` with `{"action":"list"}` then
`{"action":"resume","task_id":"TASK_ID"}` in Chat with the original user,
conversation and model connection. Resume only queries and downloads. Local
cancellation leaves the remote state unchanged.

Executable extension manifests can opt into `[execution]` with
`timeout_mode = "heartbeat"`, `idle_timeout_seconds = 180` and
`max_execution_seconds = 0`. Only explicit heartbeat lines on stderr renew
the timer. See the extension development guide for the wire format.

`vid_gen.reference_videos` accepts local MP4/MOV paths (up to 64 MiB) or HTTP(S)
URLs. Local files are authorized by the existing workspace read policy and
uploaded byte-for-byte to `${model.video.api_base}/files` with `purpose=agent`.
The selected model alias supplies the complete connection and credentials.
Files API must be available at that Ark endpoint; no separate TOS configuration
is needed. The resulting active file's `download_url` is used as the generation
reference. HTTP(S) URLs pass through unchanged and are never uploaded again.
Local reference-video Base64 is no longer supported; do not pass a Files
`file_id` directly to Seedance generation.

Preparation observes cancellation and a monotonic total deadline. Upload failure
prevents generation submission. Completed/unused uploads are deleted best-effort;
uploads that may still be needed by a remote task retain an expiry of approximately
one day. Retained generation recipes keep the original local paths, and reruns
prepare new URLs. Provider input duration limits are separate from output duration:
Seedance 2.0 reference clips should be 2–15 seconds, at most three videos and
15 seconds combined. The live Mini probe rejected a 1-second reference with a
1.8-second minimum, then succeeded with a 2-second reference and 4-second output.

`scripts/verify-seedance-reference-video.py --output <directory> --try-valid-duration`
repeats that live probe using the configured video connection; it can generate
billable video. `--environment-file <private-json>` supplies credentials from an
existing service environment without printing them; `--model-key <key>` selects
a configured video alias. Reports omit signed URLs, preserve the generated clip,
and record cleanup of the temporary remote files. The script deletes input files
only after rejection or confirmed task completion; a timed-out remote task may
still need its input, so it relies on input expiry in that case.

`vid_gen` accepts `ratio` (16:9, 9:16, 1:1, 4:3, 3:4 or 21:9) for supported
Seedance video models. It also accepts a structured `resolution`, restricted to the selected
model's supported values. Seedance 2.0 Mini/Fast allow 480p/720p and 4-15 whole
seconds; standard 2.0 additionally allows 1080p/4k. Invalid values fail before a
provider request. Audio target length is expressed in its prompt, not as an exact
duration API field.
Brush/expansion supports 32 megapixels; local crop supports 4096 px.
Review includes synchronized image zoom/pan, a before/after slider, synchronized
video/audio playback and recorded settings/actual tool parameters.
One version opens a single preview. With multiple versions the dialog pairs
the current result with another version. Use **Swap versions** or choose the
opposite side’s version to exchange the two. Narrow screens stack result details.
**Details** shows the turn and available settings and parameters. Escape closes
an open selector before closing the review.

In Web Chat, **From Canvas** shows the requested prompt, numbered edits,
available reference previews and generation settings saved at submission.
Expand the full prompt or other steps to inspect a batch or its dependencies.
**Locate on Canvas** opens the corresponding card if it still exists. Later
card edits leave the saved request unchanged. Older runs can recover prompts
and settings from retained versions matching the original turn. They may
lack references or show only the source label when no version remains.

Chat is the only generation execution entry point. Canvas starts a normal turn
in its owning conversation, including an empty one; process/tool events and
approvals remain in Chat. One ready output can run in the owning turn with a matching
model. Delegate branches to Chat workers within agent and account limits.
For a configured text choice, spawn_agent uses
fork_turns="none" and model_key (mutually exclusive with raw model); the complete
connection is independently bound and retained across follow-up/recovery. Text
claims verify the actual complete configured connection, including Default.
Media generation contracts pass model_key, with `""` selecting the original configured
default. Each claim binds a structured required
tool/parameter contract to the worker/turn. The ordinary tool path rejects wrong
tools, changed or unselected hard-parameter overrides, raw-model substitution
and unselected references/masks before provider calls. Duplicate JSON keys and
mixed-case hard arguments reject, including nested duplicates. Media result recording checks approved
tool-call provenance and actual hard parameters, not just matching turn/type.
Board result publication and run progress commit atomically; cancellation that
wins the claim revision check prevents a late output from being published.
Finish an active Chat turn before
starting another Canvas request. Canvas only retains dependency plans, claims and
chosen result versions. Browser close/reload does not stop Chat work. **Stop this
branch** interrupts its exact worker turn and cancels unfinished descendants in
the accepted run's frozen dependency plan. Readiness uses that same plan; later
board-edge edits cannot broaden or narrow the cancellation scope.
Independent branches continue. **Stop entire workflow** targets the owning Chat
turn and descendants, and is also used for legacy root-owned work. Completed
effects remain. Unrelated properties remain editable; unfinished participating
steps are protected. **Retry incomplete steps** targets only eligible unfinished
steps through the existing Chat runner. Identical request IDs replay accepted
runs rather than starting Chat twice. Restart never independently schedules pending Canvas
steps; abandoned turns require explicit retry. Only owners run models.
Legacy runs without frozen dependency metadata cannot claim additional steps or
use branch Stop. Already-owned results may finish; stop the entire workflow and
start a new run for the remaining steps.

Built-in Canvas state updates and generated media outputs use runtime-managed
storage, so Chat child agents do not need workspace write claims for them. Normal
Full/Read Only/Ask/Auto authorization still applies; this grants no arbitrary
workspace write authority and never bypasses explicit denials or human review.

Build the SPA and relay with `npm ci` and `npm run build` in web (Node 22+).
Deploy `dist/`, `relay-dist/morph-canvas.cjs` and FastCGI together and restart
the relay. Verify a WebSocket edit receives a commit. If a new operation is
rejected before a PUT reaches FastCGI, check for an older relay schema.
Preserve the open draft and use **Retry save** after reconnection. Canvas
alerts and workflow progress float in separate panels below the toolbar.
Scroll within either panel to reach additional messages and actions.
Start `npm run relay` with `MORPH_CANVAS_ORIGIN` pointing to the trusted FastCGI
HTTP origin (default `http://127.0.0.1:5173`). The single relay listens on
loopback on `MORPH_CANVAS_PORT` (5184). Proxy `/api/canvas/live` with Upgrade and
original Host as in `web/deploy/nginx.conf`. Vite uses `MORPH_CANVAS_RELAY`
(default `ws://127.0.0.1:5184`). The relay does not run generation tasks.

Teal indicates live collaboration. Cursor, selection and drag previews are
temporary and deduplicated per other account. Live edits batch for 120 ms
(up to 500 ms during typing). Amber indicates HTTP fallback during reconnect.
Check relay health and proxy upgrades. HTTP saves debounce 500 ms and refresh
every 1.5 seconds and on focus. Legacy HTTP presence expires after 30 seconds.
FastCGI validates If-Match (409 stale, 428 missing), permissions and graph
invariants. Journal replay uses a per-board sequence and operation UUIDs.
A snapshot replaces missing history after compaction, external changes or
room restart. Retention is 256 operations and 8 MiB per board.

Independent cards, individual connections and settings merge automatically.
Concurrent live moves use the last accepted position. Deletion beats stale
updates. Prompt and note text use Yjs. Review unresolved conflicts before
saving or running. Undo/redo selectively rebases up to 50 local entries.
Project history retains 20 snapshots. IndexedDB keeps up to 10 drafts per
account/board for 30 days and compresses larger pending changes when supported.
Reconnect reconciles pending edits. Viewers see the saved board and lose
undo/redo. Reopen with edit access to recover a local draft.

Limits: 300 visible objects, 3,000 retained files, 8 MiB JSON,
300 versions/step, 20,000 characters/note, 64 invited accounts, 500 comments.
Resources use revision-checked `/api/canvas/:session/resources/{template,history,presence}`;
owner-only `/plan`, `/models` and `/runs` expose previews/capabilities/runs, with
`/runs/:run/cancel`: POST with `{node_id:...}` cancels that branch; omitting node_id
cancels the entire owning turn. Invalid/unknown cancellation selectors return 400
and never fall back to a global stop. Retention is 32 recent runs, 64 templates per queried scope,
128 live presences and 192 MiB per resource scope. Private templates survive
originating conversation deletion. Editor templates cannot introduce owner file
references; reuse under another owner clears file inputs/results for rebinding.

Web allows 30 seconds to save and submit a Canvas workflow. If saving times
out, no submission is sent. If the submission response is lost, Web checks
`GET /api/canvas/:session/runs/:request_id` for up to five seconds without
repeating the POST. If the status remains unconfirmed, check the owning Chat
and run history before retrying to avoid generating duplicate outputs.

On the owner's private board, pan and zoom keep up to 64 recent image cards
hidden beyond the viewport buffer. Returning to a hidden card reuses its image
element. Versioned image metadata stays fresh for one minute. Canvas reuses
thumbnail URLs and up to 32 MiB of encoded thumbnails for versioned PNG,
JPEG, GIF and WebP files. Active cards and decoded images can use additional memory.
A changed version, eviction or a page reload can require another fetch.
Shared board links bypass this caching. With live board and session
connections, idle workflow checks run every 15 seconds as a fallback. Run
events and focus still refresh status, and active runs keep polling.

Share & discuss grants existing accounts viewer/editor access to the board and
exact referenced files at /canvases/:session, without chat or file browsing.
Editors change definitions but only owners add new file references, manage
members or execute models. Viewers export/comment. Revocation is checked on each
request and clears the board at next sync; comments use server authors.
Only FastCGI registers `canvas_inspect`, `canvas_create`, `canvas_apply`, `canvas_plan`,
`canvas_run`, `canvas_cancel` and `canvas_result`; other frontends omit
these tools, and no legacy aliases are registered. They use the authenticated
Web mapping for the runtime/root conversation, with no caller-selected actor or
session. `canvas_inspect` pages `items`, `connections`, `runs`, `assets`, `models` or `versions`
using `offset`/`limit` (default 10, maximum 20). Versions requires `node_id`; items
can filter by `node_id`. The result contains the revision and bounded previews,
never an editable internal document. `assets` supplies resource IDs for this
conversation's registered generated files. Reduce the page limit if truncated.

The first unfiltered items page includes up to eight model_options. The empty
model_key identifies the configured default (is_default=true). Use
canvas_inspect with view=models to page through the current model keys,
sizes, ratios and duration limits. Omit unrequested settings so defaults
and reference-based sizing can apply. For a requested image format, use
a listed size without ratio. For video, size is a listed preset such as
1080p. Use a separate ratio only when supported and requested.

A run summary includes first_failure when a step has an error code. Check its
node_id, error_code, provider_code and retry policy when present. A closed
endpoint ends the old assignment. The owning Chat can use canvas_apply to
configure a different compatible model on the same card, preserving inputs
and other settings. Start a fresh canvas_run with the new revision and a new
request_id for failed cards only. Keep successful outputs. See
|morph-tool-recovery| in morph.txt.
Use wait_agent for dispatched workers. After two first-page run checks with
the current run still running, Chat blocks further first-page polls and exec
until a worker wait, read, dispatch or Canvas run transition. Other pages and
asset inspection remain available.

To set options on a new card, add_generation with ref "poster", then
configure node_id "@poster" in the same creation or edit batch. Unsupported
settings reject the entire batch. For an existing card that fails plan
or run, inspect the named field and correct it with canvas_apply.
Until a successful creation, edit, plan or run in this turn, Chat blocks memory
lookups and repeats of the failed request even with a new request_id.
The third blocked attempt ends the turn. Report any unresolved constraint.

Chat, CLI and Canvas share tool recovery checks. On an HTTP 429 concurrency
refusal (`reduce_concurrency`), keep all successful outputs and retry only
refused calls in smaller groups or one at a time. Choose the batch size
separately for each model based on its results. Morph returns the batch to
the model immediately after collection. Ordinary rate limits allow automatic
retries after 250 ms and 500 ms, subject to cancellation and the deadline.
If still limited (`after_backoff`), slow down before retrying. Each refused
request allows two model-directed retries per turn without another automatic
retry cycle. Report any remaining gaps. For known limits, see
[Tool concurrency](#tool-concurrency) and `*morph-tool-recovery*`.

Local input validation leaves provider attempts available. Correct each call
independently, as in [image sizes and corrections](#image-sizes-and-corrections).
A provider parameter error allows one correction of the rejected setting.
Keep the original prompt, references and other fields. A prompt rejection
stops that output.
Avoid repeating unchanged invalid arguments. Access, credential or quota
failures require user action. Fatal errors stop automatic retries.

For uncertain delivery, check the original job before doing anything else.
Use vid_gen with action=list and the original model, then action=resume with
the saved task_id to collect it. A missing task ID does not establish that
submission failed. Check the provider. An existing job may still finish.

Use one Chat batch for independent outputs. Before generating in stages,
use the plan command `reserve_media` with an `outputs` array of 1 to 32
objects, each with a generation `tool` and its exact `prompt`. This only
registers work for the current turn. Canvas already binds work to steps.
After review or uncertain delivery, continue previously registered
independent outputs and retain successful files. A completed Chat turn can
include blocked outputs. Check the individual tool or step results.

A content review refusal stops the affected generation. Do not reword it,
switch models or delegate it again in the same turn. To start a new attempt,
replace a rejected real-person reference, or change the creative content
after a copyright refusal. Other review refusals require an explicit
Submit once response when prompted. Cancel or an unavailable prompt keeps
the submission blocked. The conversation retains fingerprints across restarts.
Renaming a rejected local file does not change its fingerprint. Remote
references are matched by their supplied identifiers.

Workflow details distinguish a review refusal from steps blocked by it.
Expand the workflow bar to read each reason under its step, even when
the card has no result. Retry skips blocked steps and their dependents.
Independent branches may continue. Resolve the issue and start a new
generation from the edited card when appropriate.

In Canvas properties, choosing an image format clears any old separate
ratio. On older cards, choose Remove old ratio to keep the current format
and reference settings. Video quality and aspect ratio remain independent.

For canvas_inspect, omit limit for the default page or use 1 to 20. Pass
next_offset as offset to continue. A rejected page does not require a write.
In canvas_create or canvas_apply, declare ref as "poster" and use "@poster" in later operations.
An error at operations[1].ref identifies the second operation. Correct the
declaration before retrying the batch.

`canvas_create` creates cards without starting a run. Pass a fresh `request_id`,
the inspected `revision` and 1–50 `operations`. Start with `add_generation`,
`add_note`, `add_frame`, `add_file` or `add_html`. In the same batch, `configure.node_id`
and `connect.target` must use an earlier new card's `@ref`. A connection
source may also be an existing card ID. Use `canvas_apply` for edits or
mixed batches. Both tools commit atomically and replay identical requests.

In the items view, `retained_by` on a file identifies a generation card that
uses it. Move or resize that card for layout. Keep its file records, including
older versions and results shared with other cards. If `canvas_apply` rejects a
removal, omit that operation and submit the corrected batch. No partial edits
were saved. A file can be removed together with all cards that use it.

`canvas_apply` takes a unique `request_id`, the inspected `revision` and 1-50 typed
`operations`: `add_file`, `add_html`, `add_note`, `add_frame`, `add_generation`, `rename`, `move`,
`resize`, `set_text`, `set_prompt`, `configure`, `set_group`, `set_reference`, `connect`, `disconnect`, `remove`,
`select_version`, `mark_final`, `layout`, or a standalone `undo`. Each action has a closed
schema. Creation accepts optional `name` (required for frames), `ref`, `x` and `y`;
notes require `text`, generation requires `modality`/`prompt`, and `add_file` requires
an `asset_id` from this conversation. For interactive HTML, save the page in the
workspace, then use `{"op":"add_html","path":"site/index.html","name":"Postcard"}`.
The path must name a readable, regular .html or .htm file relative to the workspace,
without dot segments, symlinks or control characters. Keep relative assets beside
or below the page. The board stores the file reference. See [HTML cards](#html-cards).
The server supplies metadata, IDs, sizes
and layout, reusing existing files/connections. Subsequent actions can refer to
new nodes as `@ref`. Names appear on notes/generation steps as well as files and
frames, including raster export. Renaming a file does not change its path/bytes.
For a dense graph, inspect for the revision then use one `{"op":"layout"}`
operation instead of calculating many coordinates. Optional `node_ids` (1-300
IDs/`@ref` values) limits scope; `direction` is `right` (default) or `down`.
Groups move as units, fixed groups remain obstacles, and locked/running groups
are skipped. Only positions change. Results report moved/skipped counts. The
native and Web paths share the same policy and pinned Dagre 3.1.5 engine; native
QuickJS is bounded to 5 seconds/128 MiB with no filesystem/network bindings.
Revision checks, identical-request replay and standalone undo remain in force.
Use at most one `layout` per batch. Native layout reserves available original
image dimensions plus controls with a separate 5-second header-probe budget;
saved sizes remain unchanged. Canvas options offers **Tidy layout** for the
whole board and **Tidy selection** for selected groups.
Equivalent siblings retain document order. For explicit page order, pass node_ids
in the desired reading sequence; it controls order within each dependency layer.

`configure` replaces generation settings; `set_group` assigns a frame ID/`@ref`
or null, and `set_reference` sets connection role/strength. `canvas_plan` previews
node_ids at the inspected revision with request_id. Use `canvas_run` with `request_id`, `revision` and all target `node_ids`
together. For a new run use a fresh ID and the latest revision. After
`canvas_create`, use the returned revision and the actual IDs in `changes`.
For a run started on the board, copy the saved `request` unchanged, including
any `retry_of` or paired `revision_node` and `revision_version`. The server
reuses that run. One ready output with a matching model starts automatically.
Follow the returned `input` once. For parallel branches or variants, pass
`canvas_run_id` and `canvas_node_id` to `spawn_agent` for each ready step. Workers receive the exact
inputs automatically. Return complete text or generate the requested media
once. A step marked dispatch=direct runs in the owning turn. Each media
variant admits one accepted submission per run. A confirmed provider limit
refusal allows the same owner to retry with the original parameters.
Chat records verified outputs. The last verified result completes the run
within the owning turn. For `canvas_run_busy`, check the reported run and
progress. Continue its ready steps or collect workers with `wait_agent`.
Direct results normally save at turn end. To continue sooner, inspect
`view=assets`, record the matching ready asset with `canvas_result`, and
inspect the new revision before submitting only the remaining targets.
Do not repeat accepted or uncertain calls or search the source tree for recovery steps.
The run observer checks delayed media for up
to 60 additional seconds without calling a provider. Check assets and remote
job status before a new submission. Expand workflow progress to retry one
eligible branch or all eligible steps. Approval cards show the requesting
agent, matching Canvas node and reason when available. For explicit selection,
canvas_result({run_id,node_id,text or asset_id})
records only the claiming agent turn's chosen output; media must be its own ready
asset from an approved tool call with matching hard parameters. Each variant needs
a fresh agent turn. Optional revision_node/revision_version
revise a chosen output. Recording a result does not mark it final.
On explicit user request, the owning Chat turn can use `canvas_cancel` with
`run_id` and `node_id` to stop a branch and its unfinished dependents.
Independent steps continue. The tool cannot stop its own turn or the last
active branch. Use the page controls to stop the whole run. Never cancel
to recover from an argument error.
Raw documents, arbitrary patches and fabricated file metadata are not accepted.
Batches commit atomically using the inspected revision, retaining unrelated
items/fields, connections and version/final choices. Prompt/text/input/current
version changes invalidate dependent completed steps; layout/name changes do not.
Other edits to locked cards/running steps are rejected; layout skips their groups.
Removing a card removes its
connections and detaches its frame members; it never deletes original files.
No action executes models or changes membership.

Retry an identical request with the same ID to replay its saved result without
applying it twice. Different arguments with that ID fail. Replays include the
original revision and `current_revision`; inspect again when they differ. The
latest 16 batches per board retain durable retry records and undo preimages.
Undo must be alone, uses a new outer request ID, and names the original ID inside
the operation. It requires the board to still match that batch's committed
revision, so later edits are never overwritten. Expired records cannot be undone;
undoing an undo restores its batch. Conversation deletion removes these records.
Missing Web bindings return `canvas_unavailable`; report them without retrying
or inventing session IDs. Failures preserve the board and identify the failing zero-based operation index
when available. Permissions remain Full without callbacks, Read Only denied,
Ask/Auto through available reviewers. No new configuration keys. See
`*morph-web-canvas*` in `morph-fastcgi.txt` and
[research and requirements](../../../docs/web-canvas.md).

The composer remains editable while a turn runs. **Send feedback** targets that
turn through the existing runtime input queue, with `expedite: false`. It waits
for the next normal input boundary and never
starts a second primary turn. Pending feedback appears as right-aligned bubbles
above the composer in send order. The shared status row collapses the scrollable
list and shows the count, including unconfirmed messages after a turn ends.
Mixed delivery states are labeled individually. Each bubble disappears when
`react.user.steer` or stored history confirms consumption. The last confirmation
removes the group. It then enters the transcript at that input boundary, between
earlier work and the steps that follow it. Failed/stale sends
retain the draft. **Stop** targets the current turn and preserves the draft and
completed work.
**Stopping** clears when that turn's terminal event or an inactive runtime
snapshot arrives, restoring normal **Send**. The stopped/error notice and
`turn_end` can share a runtime sequence; both are processed without duplicating
replayed notices.

Choose **New conversation** in the sidebar to begin a chat. Conversations
are grouped by local update date under **Today**, **Yesterday**, **Last 7 days**
and **Earlier**. **Search conversations** matches part of the current title
across all your named conversations on the server, including older ones you
have not loaded. Message text and legacy Web display labels are excluded.
**Load more** adds up to 50 matches, most recently updated first. Press Escape
in the field or select **Clear search** to restore the ordinary list with
100 conversations per page. Select a speech bubble or
its title to open that conversation. Use the ellipsis to check the update
time, use the pencil to rename the conversation or choose **Delete chat**
and confirm. On desktop, hover over a row or move keyboard focus to it to
reveal the ellipsis. The current row and touch screens show it directly.

Session drafts and active SSE streams survive navigation within the browser tab.
The sidebar marks running sessions, pending interactions and new background
responses. Hidden tabs close idle streams to free HTTP/1.1 connections.
Active turns keep streaming. When a tab becomes visible, the viewed session
resumes from its last event ID when available. This state is in memory;
reload clears drafts and activity indicators, and opening a session restores its
runtime snapshot. Execution process defaults to a compact **Took Ns** disclosure
(**Working Ns** with a single shimmer when work starts). Main and child-agent
feeds do not repeat a separate Working row beneath the disclosure.
The main conversation displays the first text or tool output fragment
immediately and groups rapid follow-up fragments for display about every
60 ms. The stream processes every event in order. Final replies, approvals,
questions and stop events update the display immediately. Process details
render on first expansion and keep tool rows open across a collapse.
One active Working disclosure stays visible from turn start through turn end,
including before execution records arrive, during Plan-only work and while
awaiting feedback. Plan creation/updates do not hide it or reset its timer.
While active and collapsed, the preview shows the two most recent tool
invocations in start order, excluding Plan tools. The quieter upper row shows
the preceding call and its latest output or operation. The lower row shows the
latest call, its operation and its latest output. Icons indicate running,
completed, failed and stopped calls. Times use recorded call timestamps.
A count shows other running calls outside the preview. Later output updates
its own row in place and cannot override a terminal result or reorder calls.
Only a new invocation fades in with a slight upward motion. Reduced motion
disables this transition. Hover for truncated text. Click either row to open
details. Collapsing restores both rows without replaying the transition.
The preview disappears at turn end.
Expand it to see one row per tool invocation, then expand a row to see its
output/result and generated-file links. A tiny braces icon beside the disclosure
arrow reveals original call parameters as formatted JSON on hover. Missing request
parameters are marked unavailable. Wrapped values keep their JSON indentation. Move into the panel to scroll or select text.
Click the braces or press inside the panel to pin it while dragging the scrollbar.
Use Escape, the close button or an outside click to dismiss it. Arguments stay out of the inline output, and
row clicks still expand/collapse results. Duplicate raw-response details are omitted.
Inside the expanded process, model-provided reasoning, tool prefaces and
reflections appear in order alongside tool calls. A leading icon identifies
the type, followed directly by the text.
Each entry shows one line. Click a truncated or multiline entry to expand it
in place. Use the arrow to collapse it. History restores available saved text,
including reasoning attached to the final response.
Reply content renders outside the process as model content chunks arrive. There is no artificial typing animation, frontend
pacing queue or wait for final completion. The final response confirms or updates
the same reply without duplicating it; stopped turns retain received partial text.
Parallel call, stream and result events update the same row by
turn ID, tool-call ID and tool name; missing IDs are not guessed. Elapsed time is
wall time, not summed parallel durations. History uses recorded timestamps; when
timing is unavailable, **Process** appears instead of a fabricated duration.
Plan and update_plan invocation rows and derived completion records are hidden
only in the feed. Tool execution, interfaces, persisted records and Plan state
updates are preserved. Agent reports remain inside the collapsed process.
Tool names use centralized labels in the selected Web interface language. Known Exa MCP search/fetch tools and
`deepseek_web` use functional labels with the provider name; DeepSeek's label and
icon distinguish its `search` and `fetch` actions. Unmapped tools retain their
original names. Hovering a row reveals its original technical identifier.
Start agent rows show the full server-returned `agent_id`, not the request's
`task_name`. Long IDs wrap without ellipsis; an unknown ID is not inferred.
Completed rows use neutral tool-type icons instead of success ticks. Commands,
agents, waits, files and media each have matching icons; unknown plugin/MCP tools
use a wrench. Running, failed and stopped calls retain distinct status indicators
and accessible labels.
Human input, answers and errors retain their arrival boundaries. Pending questions
and approvals remain visible as independent cards below the elapsed-time summary,
even while process details are collapsed. Answer drafts survive disclosure changes
and parallel tool results; approval cards retain the requested operation details.
Question prompts and option labels render sanitized Markdown. Clicking formatted
option content selects the choice; submission preserves its original Markdown.
Questions, choices, custom inputs and saved results remain Markdown source in
storage and model input. HTML rendering happens only in the display layer.
Approval markers use readable labels such as **Tool approval requested.** for
live requests, snapshot recovery and resolved feed entries. Existing explanatory
messages are preserved; protocol kinds are not displayed as status text.
Opening the process or a call, or scrolling up, pauses conversation following;
**Latest messages** resumes it. This overlay hides at the bottom or when content
fits, including after resizing or collapsing details, and adds no scrollable
space. Reaching the bottom hides the button without undoing an explicit reading
pause. The **Working** timer keeps counting after the shimmer ends. The header
dot pulses once and stays visible while work continues. Reduced motion and
forced colors disable the shimmer and pulse. Tool and workflow spinners
turn in eight steps per second. Waiting, starting and stopping messages
remain visible.
Conversation following responds to visible layout changes rather than hidden
token deltas. Tool stdout/stderr use wrapped, bounded output; text results render
Markdown and other structured results appear as JSON.
Manually opened tool output stays open when the tool finishes. Typing, streaming
and file-panel changes preserve existing media previews, playback and link focus.
Draft edits do not rebuild the transcript; input resizing happens before paint.
After successful account verification, transient network/server errors in the
background check keep the current conversation and draft mounted while checks
retry. Access rejection still blocks the app, and server authorization applies
to every API call. First entry requires a successful account check.
Another primary turn in a busy session returns 409.
Cancel/steer actions require the expected `turn_id`; answers/approvals require
the exact interaction `request_id`. Late/repeated replies are rejected.

Idle SSE connections share workers. New events wake the matching session's
subscribers. Each worker delivers up to 32 events per pass. The total connection
limit is `MORPH_FCGI_STREAM_THREADS` (default 32) plus `MORPH_FCGI_STREAM_QUEUE`
(default 256). A full pool returns a retryable 503. The libuv loop watches for
disconnects and drops streams when a record write stalls for five seconds.
Keep client abort propagation enabled on the reverse proxy. Idle heartbeats
and authentication checks use a 15-second interval. For high concurrency,
check proxy and file descriptor limits. On macOS, if model calls fail with
an OS error under load, see the libcurl setup in `src/sapi/fastcgi/README.md`.

Streaming deltas use a 4096-record / 16 MiB memory ring. SSE reconnects replay
retained records; expired cursors and service restarts return `resync_required`
plus a snapshot. History is read from runtime, not from a FastCGI event table.
The former runtime-pool, event-retention and action-retention environment knobs
no longer control FastCGI. A legacy shared database is rejected; use a new Web
store/runtime root and sign in again. No automatic core-history migration runs.

Web agent mailbox deliveries (`react.agent.mail` or history `source=agent_mail`)
are displayed as collapsible agent reports, labeled with their sender and message
type. They are not human messages, even though the model-facing history role is
`user`. Expanded reports render Markdown and retain the original envelope in
secondary details; snapshot/reconnect presentation follows the same rule.

The Web **Files** panel browses the authenticated user's Workspace and Outputs.
Thumbnail rows show local modification time below the name. Hover over a name for
the full path, available creation and modification dates and tag names.
Creation time uses filesystem birth time when available.
On desktop, **Hide conversations** beside the Morph brand collapses the session
list to a narrow rail. **Show conversations** on the rail restores it; the choice
is remembered in this browser without clearing drafts or interrupting sessions.
On narrow screens, **Open navigation** continues to open the conversation drawer.
This browser remembers whether Files and Canvas are open independently for
each conversation. Refreshing or returning restores both choices. New
conversations start with both panels closed. Shared canvas links open the
board without changing the conversation layout.
On narrow screens, Tab skips the navigation drawer while it is closed.
Desktop dividers use the release position even during a quick drag. Minimum
widths are 200 px for the expanded conversation list, 340 px for Chat, 420 px
for Canvas and 330 px for Files. Each can use the remaining space without a
fixed or percentage cap. Below 760 px of combined Chat and Canvas space,
Canvas takes that area while open. Widen it to restore the previous layout.
When Chat and Canvas fit side by side, drag the divider 24 px past the 340 px
Chat minimum and release to collapse Chat. Drag back or press Escape before
releasing to cancel the collapse. **Hide chat** and **Show chat** appear
beside the conversation list toggle in the expanded sidebar and below it on
the collapsed rail. Showing Chat restores it at 340 px. The browser remembers
the collapsed state for each conversation.
Closing Canvas always reveals Chat and preserves its draft.
Desktop panel widths are adjustable: drag the conversation list's right edge,
the divider between chat and Canvas, or the Files panel's left edge. The chat/Canvas
divider is available when both panes fit side by side; its default gives chat 40%
of that space. Each width is remembered in this browser, independently
of `config.toml`. Double-click a divider or focus it and press Enter to restore its
default. Arrow keys adjust by 16 pixels (Shift: 64); Home/End reach the current
limits, and Escape cancels a drag. Narrow layouts keep the navigation drawer and full-width
Files view without resize handles. Resizing preserves drafts and media playback.
Chat spacing and composer controls follow the chat pane's actual width rather
than the browser window. Narrow panes use compact controls with accessible names.
User prompts and assistant replies share the same left text edge. User messages
have a subtle borderless background that extends beyond the text to retain padding,
with regular-weight body text.
Chat code fences wrap to the available width without adding line breaks to copied text.
Web code fences and source readers use lazy-loaded Sugar High highlighting with
light/dark colors. Fence labels and source filename/MIME types select C/C++, CSS,
Diff, Go, HTML/XML, JavaScript/JSX, JSON/JSONC, Lua, Markdown, Python, Rust, Shell,
SQL, TOML, TypeScript/TSX or YAML. Unknown languages and plain logs remain uncolored.
Job commands use Shell; approval argument blocks use JSON. Streaming text appears
immediately while highlighting updates are coalesced. Highlighting falls back to
plain text above 64,000 UTF-16 code units or 10,000 tokens per chat block.
Collapsed chat output still copies the complete original text, and source-file
readers remain unfolded with scrolling.
Each tool invocation uses one row at
its first received record. Request, process and result events update that row
even across intervening messages or parallel calls. Identity includes turn,
tool-call ID and tool name; repeated calls of the same tool remain independent,
and missing call IDs are never guessed. Expanded rows show readable tool output,
results and generated-file links, without request details. Messages and other
invocations keep their relative delivery order, without turn grouping or sorting.
Restored history follows `sequence_no`.
Consecutive execution records are presented inside a collapsed elapsed-time
disclosure; tool headers have no enclosing border or horizontal inset.
The session Plan panel floats immediately above the composer at the lower-right
of the feed. Its collapsed state is a compact progress strip. **Latest messages**
is anchored independently at the bottom beside Plan/Jobs, so a panel's height does
not push it upward. It stays centered where possible, shifts left to avoid panels,
and stacks above them only when their actual widths cannot fit side by side.
This adapts to sidebar/file-panel resizing and collapsed panels in main and child
feeds. Feed height stays unchanged, and content outside the panels remains interactive.
The plan stays visible while work runs. Completed tasks show check marks and the
header shows completed/total. Pending, in-progress, failed and skipped states
remain distinct. Collapse the panel or choose among multiple plans; long lists
scroll within its bounded reader. Core plan events and successful tool results
drive progress, with history/snapshot recovery. Successful native `plan` create
and update results display immediately without refreshing the page. A live
result's complete `data` registry takes precedence over its promoted outer
summary. An unacknowledged request or
turn completion never completes unfinished tasks automatically. Completed plans
stay in the same panel with completed/total status; they do not add a **Plan
completed** record to the feed. Task completion and pending questions/approvals
preserve the user's expanded or collapsed checklist; they do not automatically
collapse it. History/recovery updates the same component, and child feeds show
independent Plan panels. The server interfaces and plan records are unchanged.
The Web header's **Jobs** action opens this conversation's background processes.
A compact **Jobs** strip also floats while processes run, alongside Plan. Expand
it and select a process to inspect its description, command, working directory,
duration, status, exit code/signal and retained stdout/stderr. Services and
monitors stay running independently of turn completion. Visible lists and
selected running output refresh every two seconds; process lifecycle events and
turn boundaries refresh inspection immediately. **Refresh background jobs**
retries failures. **Back to jobs** returns from output to the list. Selection
stays on the process ID as its state changes.
Closing the panel keeps a compact strip while jobs run; after they finish, the
closed strip hides and the header's Jobs entry retains access to completed
results. An open output reader stays open at completion. Old-runtime jobs use
core's Unavailable status and omitted output is labeled. The panel shares Plan's
small overlay area and does not reserve a full-width feed row. Opening Jobs
temporarily compacts Plan; opening Plan closes the Jobs reader. Reads use
`GET /api/sessions/:id/jobs` and `/jobs/:job` through authenticated session-bound
runtime queries; they do not consume output cursors, start model turns or change
process state. Tool/turn completion never implies process success.

The Web header's **Agents** action opens the current conversation's sub-agent
roster with canonical paths, assignments, status and current activity. Its count
includes queued/running agents. The list refreshes every two seconds while open
or work is active, and immediately on agent lifecycle events. Select an agent
to read its independent feed using the same reasoning and tool lifecycle
components as the main conversation. Delegated input is labeled **Assignment**;
child answers retain the agent's identity. Linked Canvas assignments show
the assigned node's prompt and **Locate on Canvas**. Expand **Original
instructions** to inspect the dispatch text. A worker handling one variant
shows its own task even when the parent requested a batch. Before execution, the
assignment can already show the submitted prompt from the parent dispatch.
When the prompt is unavailable, the same message shows the assigned task
description or name. Status stays in the header. For older runs with retries,
Chat uses the successful call for that turn and ignores failed attempts.
**Back to main conversation** restores
the main feed, draft, expanded details and scroll position. Visited child feeds
retain their own scroll and details while switching. **Refresh agent feed**
retries failures while retaining existing output. This view is read-only; it
does not provide follow-up/interruption controls or start model calls.
Selecting a child pushes `/sessions/<session-id>?agent=<encoded-canonical-path>`
into browser history. Back and Forward restore the main or child feed; opening
or reloading a child URL restores its feed after the roster loads. **Back to main
conversation** traverses history back to the existing main entry, even after
switching children or reloading, without adding an entry. A directly opened child
URL with no recorded main entry is replaced with the main session URL instead.
`GET /api/sessions/:id/agents` and `/agents/events?agent_id=<encoded-path>` use
authenticated, session-bound `agent.list`/`agent.subscribe` requests. Retained
events and their sequence frontier reconcile with later live events without
duplicates. Child execution is isolated from the main feed during streaming and
recovery; delivered mailbox reports remain attributed main-feed entries.
Opening Agents closes Jobs and temporarily compacts Plan. There are no new
settings; the existing `[agents]` configuration controls delegation.

Only consecutive chunks of the same text stream extend the current row. Different
reasoning/Working sources and intervening messages never join across a boundary.
Identical text from distinct events is preserved; only replayed transport IDs or
runtime sequences are deduplicated. Final completion replaces its current answer
preview without moving surrounding rows. Live questions and approvals stay at
their arrival positions. History loads 100 records at a time; **Load earlier
messages** follows the previous sequence cursor and retains loaded pages, without
moving live rows. Generated files are compact, indented links within their owning
tool block and stay visible when its details are collapsed. Backend attachment
and call identities determine ownership; the browser never guesses from proximity.
Late files join their identified invocation card; unmatched files retain their
delivery position with an owner label. Files are also
available in Files. Intermediate images/videos never insert
standalone media cards. Final replies show media where the model explicitly
references it. Each tool block or reasoning row expands independently for reading.

Each response footer offers copying the original Markdown, quoting the entire
response, sharing and helpful/unhelpful feedback. Quotes appear at the top of the composer
as removable, expandable blocks without replacing text/files; they are sent as text
through existing turn/feedback requests. Navigation and failed sends preserve
quotes; reload clears them. Ratings are exclusive and cancellable, persisted in
the separate Web database table `fcgi_response_feedback`, keyed by authenticated
user, session and stable persisted response ID. History restores the saved rating
across reloads/devices; deleting a session removes its feedback. Ratings become
available after the response is persisted. Failed saves preserve the previous state
and show an error. `PUT /api/sessions/:id/responses/:response/feedback` accepts
`rating: "up"`, `"down"` or `null` (cancel). History includes `feedback_id` and
`feedback_rating`; stale or foreign response IDs are rejected. Core is unchanged
and ratings are not sent to the model. Earlier browser-only ratings are not imported
because they lack a stable persisted response ID.
Sharing creates a public, read-only snapshot link for one saved response,
excluding other messages and execution details. Referenced files are included
initially and can be excluded before **Create link**. The server reads the saved
answer, verifies file access and copies at most 16 regular files, 8 MiB each and
16 MiB total. Symlinks, hard links and special files are refused.
The snapshot counts toward storage quota; later conversation and
file edits do not change it. Raw HTML, external image loads and executable image
previews are blocked. Files remain downloadable without exposing private APIs.
**Copy link**, **Open link** and **Revoke link** replace HTML export. Reopening
sharing restores the existing link; revocation releases its storage and stops
future reads. A new share after revocation gets a different secret. Session
deletion removes its shares; disabled accounts' shares are unavailable. Already
saved recipient copies cannot be recalled. Failures retain the link for retry.
Anyone with the complete **/share#shr_<secret>** URL can read without signing in.
The 256-bit random secret travels in a separate Share authorization header,
not in HTTP URLs or account credentials. Public requests omit cookies, use
no-store/no-referrer/noindex, and have no write or execution route. Preserve the
fragment when forwarding links. Creation/public reads allow two concurrent
memory-heavy requests per process; temporary 429 failures support retry.
Use HTTPS and a recipient-accessible hostname;
localhost URLs cannot be shared across computers.

Managed images, videos, audio and generated files referenced in final replies use
compact file cards with titles and metadata. Ordinary image/video/audio Markdown links and
embedded media use the same cards, including workspace files. Markdown table
headers and cells display managed media as compact named links, opening the file
viewer on click without mounting cards, players or fetching previews in the table.
Image syntax uses its alt text, or the managed filename when alt text is empty.
This presentation rule leaves stored Markdown unchanged. Intermediate outputs
use execution-file links. Image cards show actual pixel dimensions and display
aspect ratio. Video cards also show available duration, average frame rate, codec
and audio presence/codec, including fractional rates such as 29.97 fps. Rotation
and nonsquare video pixels are included in the display aspect ratio. Unknown
values remain absent, rather than guessed from prompts or generation settings.
Audio cards use compact custom controls over the native audio engine: circular
play/pause, a seekable timeline, elapsed/total time, speed and mute. They do not
autoplay or preload Chat audio; known header duration is shown before playback,
and an unknown total stays unknown. **Open file**, **Add to canvas** and
**Use in message** sit below the player. On generated audio cards, select
**Generation prompt** to view the recorded text, copy it or retry.
**Open file** opens the file manager. Audio without a native stream retains
**Preview** to fetch bounded content. MP3, WAV, M4A, AAC, FLAC, Ogg/Opus and WebM audio links
(including morph-file:// references) reuse the same card and file actions.
The card shows the title, format, size and available sample rate. Duration,
channels, codec, bitrate and bit depth are available from the **Media information**
icon beside the title. File-manager audio uses the same player
in a centered preview, with duration/sample rate/channels kept in the toolbar and
codec/bitrate/bit depth in **Media information**. **Retry audio** reloads a failed
stream without generating media. Unknown formats/codecs retain file actions and
original downloads; the browser determines which audio it can play. Native loaded
metadata can supply duration if probing fails, without guessing other properties.
File-manager image/video viewers group passive aspect ratio, dimensions and file
size in a compact toolbar, with video duration and average FPS kept visible.
**Media information** opens codec/audio and other details, with **Retry media
details** after a failed probe. They share the version cache with reply cards.
If probing fails, native preview
dimensions/duration remain available without invented FPS or codec values.
Shared Canvas previews use only their authorized decoder measurements and keep
their cache separate from private managed files. Converted HEIC preview dimensions
are not reported as original dimensions.
Cards and expanded previews fit the available width; actions wrap as needed.
**Add to canvas**, **Generation prompt** and **Use in message** show labels next
to their icons on wide cards and on hover on narrow cards.
Narrow file viewers consistently use named icon actions, including
**Download**, without horizontal overflow.
**Preview** expands full content on demand; nearby cards can load thumbnails for
HEIC/HEIF, video posters and still WebP thumbnails of PNG/JPEG/GIF/WebP
files up to 64 MiB and 64 million pixels. Chat reply cards use a 256 px edge.
Files and personal Canvas use 512 px. If only the file icon appears, check
the matching morph-js-runner and libvips WebP support beside morph-fastcgi.
GET /api/sessions/:id/files/content accepts thumbnail=128, 256, 512 or 1024.
The server checks file access before serving cached data. User-scoped BLAKE3
keys and private ETags reuse unchanged content. The persistent thumbnail cache
under MORPH_FCGI_RUNTIME_DIR/thumbnails evicts least recently used WebP files
above 1 GiB. Videos never autoplay in Chat. Visible image/video/audio cards fetch media details separately through
**GET /api/sessions/:id/files/media**, using the existing authorized root/path or
artifact reference and optional exact file version. This read-only endpoint uses
ffprobe on the confined file descriptor, a five-second deadline, bounded output
and fd-only input protocols. It never runs a model or transcodes media. Two detail
requests run concurrently; unmounted queued requests cancel, and results cache by
file version. Missing ffprobe, unreadable headers or unsupported formats leave
the card usable with unavailable details; native previews can still supply dimensions.
Audio header reads use the same bounded descriptor-only probe and version cache;
embedded cover art does not become an audio aspect ratio or video stream.
For generated files, select **Generation prompt** (the question mark) to open
the recorded prompt, including in file previews. The window stays within the
viewport; long prompts scroll beneath its fixed **Copy** and **Retry** controls.
**Copy** preserves the exact prompt. **Retry** sends a new generation message
using it in the current conversation after the current turn has finished,
preserving the composer's draft, quote and attachments. A failed request keeps
the prompt open for another attempt. Copy and Retry are disabled when no prompt
is recorded. Close the window with its close control, **Escape**, or a click
outside. Images without generation metadata omit the question-mark control.
Look for the round speech bubble with a plus sign on file cards, in file
previews and on Canvas. **Use in message** adds a file to the current session's
composer and focuses it without replacing the draft. Inside the composer,
attachments sit above the text. **Attach files**
and **Mention a resource** sit below it on the left. Click the up arrow on the
right or press **Enter** to send. Narrow panes use icons. A running turn keeps
**Stop** and **Send feedback** separate.
Files show a single-line name, format and size. Previews
include HEIC/HEIF images, video posters and available audio covers. A group of
images uses compact thumbnails. Click the name or preview to open the file.
The row adapts to the pane width. **+N** shows the number of hidden attachments
and opens a scrollable list or image grid. Click the count again, use the close
button, click outside or press **Escape** to dismiss it.
Attachments can be removed, deduplicated and submitted with or without
text, up to 16 per message. Navigation and failed sends preserve them; successful
sends preserve edits and newly added files made during the request. Running turns
receive attachments through the existing feedback queue with `expedite: false`.
Draft attachments are held in browser memory and clear on page reload.

Sent questions show attached images and videos as a row of thumbnails.
Video thumbnails show a play symbol and the duration when available.
Other files keep their names. Click a thumbnail to open the file.

Image and video **@** tags show a thumbnail. Hover over the tag or a thumbnail
in the picker, attachments or Chat history to inspect the file without opening
Files. The card shows the name, format, size and available dimensions. Move into
it to play, seek or enlarge. Videos wait for **Play**. Move away or press
**Escape** to close the preview. From the enlarged view, **Escape** returns
to the card first. On touch screens, tap the thumbnail to preview, then tap it
again for its usual action. Tap the name in the picker to insert directly.
Previewing alone leaves the draft unchanged.

Click **Mention a resource** or type **@** to search draft attachments, current-session uploads, registered artifacts, named canvas cards,
Frames, the entire canvas and synced templates. **@morph-file://workspace/path** browses
file-manager workspace paths; generated outputs use **morph-file://output/path**. **@morph-canvas://card-id** references a card or
Frame in the current conversation. Canonical cross-conversation references use
**morph-canvas://session-id/card-id**; omit the card ID for the entire canvas.
Generation references append **?version=version-id** to pin the chosen result.
Synced templates use **morph-canvas://session-id/templates/template-id**, optionally
followed by **/card-id**. Legacy file links remain valid; the earlier short
files:// and canvas:// spellings are accepted aliases, not the canonical format.

Draft attachments rank first. **Load earlier files** pages through completed
uploads and registered artifacts, newest first. A copy or a link in a message
does not add a file to this list. Repeated uploads remain distinct. For other
files use **Files**, `@morph-file://workspace/` or `@morph-file://output/`.
Canvas resources remain separately addressable. Older conversations recover
explicit attachments with an original upload path or a matching retained receipt.
Files without that evidence remain accessible through directory browsing.
At most 20 matches are shown. Use arrows, **Enter/Tab** to insert, or **Escape**
to dismiss. Enter does not submit while the picker is open. Email addresses and
IME composition keep their existing behavior. File references open the file
preview; canvas references reveal the source card/Frame, or open another canvas
in a new tab. Synced template references have a read-only preview.

Canvas **Use in message** adds resource attachments without modifying draft text.
A Frame stays one removable attachment with a card count. The server resolves its
contents, notes in original Markdown and selected generation versions for Chat.
Empty frames and unfinished steps can provide structure/direction. Missing files
or revoked access prevent submission and preserve the draft. Shared readable media
is copied into the consumer's workspace under normal storage quota and confined
file checks. Resource selection never starts a model or permits implicit edits.

All input resources use URI identity plus presentation metadata. Attachments and
inline references are deduplicated; limits are 64 references, 16 distinct files
and 2 MiB resolved context. Running turns receive the same references through the
existing feedback queue. The feed and restored history show named references;
model-only metadata is hidden in presentation. No configuration key is added.

Paste clipboard images or screenshots into the input with **Cmd+V** (macOS) or
**Ctrl+V**. They upload directly into the existing attachment list, without a crop
dialog or automatic message submission. Plain text still pastes normally,
including text alongside an image. Image URLs and HTML without image bytes are
not uploaded. Failed pasted images keep their bytes for **Retry upload**, which
retries only unfinished files; **Discard failed pasted images** clears the retry.
The existing 16-file and 64 MiB-per-file limits and running-turn feedback path
apply. Unuploaded clipboard selections clear on navigation or reload; completed
uploads follow ordinary draft/file retention.

Use the paperclip or drop files anywhere in the main Chat conversation,
including the input. Both paths preserve the draft and open images and videos
one at a time in selection order. Other files upload immediately, even in a
mixed selection. Canvas and Files keep their existing upload behavior.

Choose **Attach original** to keep the current file unchanged. When several
media files remain, **Attach all originals** uploads the current and remaining
files unchanged. **Skip attachment** or Escape skips just the current file.
**Retry upload** retries only unfinished uploads. **Discard failed attachments**
clears the retry. The 16-attachment limit, file size limits, storage quotas
and queued feedback still apply.

Folders are unsupported. Text and URL drags retain normal behavior. Read-only
agent feeds and offline idle conversations do not accept uploads. Completed
and in-flight uploads stay with their original session. Navigation or reload
clears pending previews and unuploaded retry selections.

For images, drag to draw a crop, then move or resize it with the mouse,
touch or arrow keys. Expand Capture region (%) for numeric bounds. Reset crop
restores the full image. Attach selected region uploads just the cropped PNG.

For video, Extract frame and Trim video share the Canvas preview and thumbnail
timeline. Play or scrub to a moment. When the browser can estimate a local
frame rate, use Previous frame and Next frame for finer control. Frame numbers
are approximate, especially for variable-rate sources. Add current frame
captures a PNG. Remove unwanted thumbnails and attach the rest in capture
order. Crops and frames keep native pixels up to a 4096-pixel longest edge.
Only the PNGs are uploaded for these actions. Unsupported browser media can
still be attached as originals. Uploading alone never starts a model turn.

In Trim video, drag either handle or move the highlighted interval. Use the
seconds fields for precise bounds. Arrow keys adjust by one frame when a rate
is available or 0.05 seconds otherwise. Shift with an arrow moves one second.
Preview selected clip plays the interval. Capture region (%) can crop frames
and clips. Attach selected clip sends the source temporarily for encoding,
then retains only the H.264 MP4 with AAC audio when present. This export uses
a single request. Retry preserves the selection.

The raw upload endpoint accepts `clip_start`/`clip_end` seconds and optional
`crop_x`, `crop_y`, `crop_width`, `crop_height` percentages (0, 0, 100, 100 by
default), with an `.mp4` output name. Ranges are at least 0.05 seconds, fit the
source and end within 24 hours. The server needs ffmpeg/ffprobe on PATH with the
fd protocol, libx264 and AAC; no new Morph settings are needed. Source and output
files each have a 64 MiB limit. Probe/encode share a 120-second monotonic deadline
and cancel on shutdown or oversized output. File/network input protocols and
playlists are disabled; processes receive only inherited media descriptors.
Invalid ranges/media return 400, missing executables 501. Original uploads and
frame captures do not require these executables.

`POST /api/sessions/:id/files?name=...` accepts raw `application/octet-stream`
bodies and returns file-manager metadata (201). Authenticated uploads are saved
under the user's `workspace/uploads/upload_<random-id>/<filename>`; no destination
path is accepted. Files may be empty or binary and are limited to 64 MiB each.
New uploads atomically reserve the user's cumulative storage before receiving
bytes, sharing the limit with artifacts and concurrent uploads. Exhaustion
returns 429 `storage_quota_exceeded`. Video clipping reserves temporary source
and output space, then keeps only the final clip's charge. Failed transfers
release reservations after cleanup; completed uploads stay charged across
restart and session deletion because workspace files remain. Older uploads are
not retroactively charged. Abrupt termination or failed cleanup can retain a
conservative reservation. No additional configuration keys are required.
Names allow 240 UTF-8 bytes without paths/control characters. Symlinks and
cross-user sessions are rejected; incomplete files are cleaned up and duplicate
names get separate directories. The bundled nginx config sets
`client_max_body_size 64m`; custom proxies must permit the same size. JSON APIs
retain their 4 MiB limit; `/api/canvas/` accepts 9 MiB envelopes for boards
limited to 8 MiB. No additional Morph configuration keys are needed.
Each original/crop/video clip/frame uses one of the 16 attachment slots. Sending waits for
uploads; failed uploads retain completed attachments and the selection for
retry. Partial frame retries upload only remaining frames. Removing a draft
attachment does not delete its uploaded file. Uploaded files survive reload and
restart and stay in **Files**; local selections before upload clear on navigation
or reload.

Submission validates file references against the authenticated user's mounts,
rejecting missing files, directories, special files, symlinks and cross-user
paths before runtime submission. The existing runtime input protocol receives
local paths; human-facing history retains file-manager references. Uploaded
bytes live in the user's workspace; no core changes are involved. Generation prompts are persisted once per
artifact in the independent Web ORM. Older artifacts are matched against up to
500 runtime history entries; missing provenance is labeled unavailable.
The backend attaches artifacts to their originating tool-result messages in both
the messages API and recovery snapshots. The browser uses that association and
artifact IDs, without guessing origins or appending the entire file inventory.
Files without a recorded origin remain in the file manager.
The file manager defaults to **Current session**, collecting registered outputs,
local message links and attachments progressively from history, live results
and current draft. Each batch reads at most 50 artifact entries and 50 messages,
then resolves up to 50 references, with six metadata requests at most in flight.
**Load more files** continues pending references and older history, including
when the current batch has no files. Duplicate resolved paths appear once; unavailable files and
directories are omitted. Script-created files require a recorded artifact or
message link for this tab. **Workspace** and **Outputs** retain shared directory
browsing. Draft-only attachments do not survive reload until submitted.
Files starts in thumbnail view and remembers the view you choose. Directories
come first, then files, newest modification first within each group. Compact
list hides the dates. Hover over a tag dot beside the size for File actions.
Use the footer to select all, tag the selection or review shortcuts.
Source previews highlight large files in sections near the viewport. The
complete text stays available for search and copy. In Markdown preview, long
lines inside code and text blocks wrap to the panel width. Copy preserves the
original line breaks and indentation.

In Files, click to select and double-click or press Enter to open. Space opens
the preview. On touch screens, tap to open or long-press to start selection.
Adjacent selected rows share one highlight in both list views. Grid tiles
remain individually highlighted. A thin outline shows keyboard focus.
Use Shift for ranges, Command/Control-click to toggle and drag empty space or
a timestamp to select a rectangle. Escape cancels a drag. Command/Control+A
loads remaining pages for selection. Check the count before acting. Right-click
or use File actions to add named color tags, copy or cut. T opens the actions
menu. Control+1 through 7 toggles tags and Control+0 clears them. All tags
filters the list. Use the header tag button to manage tags.

Use Command/Control+C, X and V within Files. Navigate to Workspace or Outputs
to paste. Current session aggregates references and has no destination directory.
With Files and your conversation's Canvas open side by side, drag a filename,
thumbnail or selection onto the board. The first new file card is centered at
the drop point. Additional cards appear in rows. Existing cards are selected
in place and folders are skipped. This references the original files without
moving or uploading them. Escape cancels the drag. Canvas Undo reverses a
batch in one step.

Drag names, thumbnails or a selection onto a folder, parent arrow or mount
to move. Hold Option/Alt to copy. Backspace goes up. If a name is taken, Files keeps
both entries (report.pdf, report_1.pdf, report_2.pdf). Copies consume storage
quota. Moves preserve tags. When an old path is missing, conversation and
Canvas readers can follow moves made in Files using the recorded identity.
An existing path takes precedence. Shell moves do not update this history.

The context menu shows keyboard shortcuts beside the actions. Use Up and
Down to navigate it, Enter to choose an action and Escape to dismiss it.
Right-click an item to open, rename (F2), tag, copy, cut or move it to Trash
(Delete or Command+Backspace). Right-click empty space in a directory to
upload, paste or create a folder (Command/Control+Shift+N). Trash lets you
restore items to their original parent. Trashed files still occupy storage.
Enter a folder name or rename a file at the top of the list. Press Enter to
save or Escape to cancel. Rename selects the stem and keeps the extension.
Confirm trash and tag deletion in the panel. Right-click empty space to refresh.
Command/Control+Z and Shift+Command/Control+Z undo and redo tag edits and
file commands, including copies, while the panel stays open. Clipboard and
undo stacks are temporary. A changed source can prevent undo. Check individual
results after partial failures. Cancelling a background copy stops remaining
work and keeps published files. Open panels periodically refresh server state.

Drop external files on a folder, mount or directory, or use Upload files.
Dropping on Current session targets the workspace root. The collapsible
Uploads panel shows progress by source for Files, Chat and Canvas. It stays
available when Files closes or you switch conversations. Pause, resume or
cancel individual transfers. Cancelling frees the reserved space. Uploads
do not enter the undo stack.

Files uses resumable uploads for every file. Chat and Canvas use them for
all original videos up to 64 GiB and other files from 4 MiB to 64 MiB,
subject to storage quotas. Smaller non-video files use a single request.
Resumable Chat and Canvas uploads go to the workspace root with a numeric
suffix on name collisions. Existing processing and model limits still apply.
After a reload, reopen the originating conversation and choose the original
file in Uploads. The browser verifies the name, size and previously received
bytes before resuming. A completed transfer returns to the Chat draft,
Canvas board or Files destination that started it. If browser storage is
unavailable, pending server uploads can still be resumed from Files.

The Web Agent tool file_tags lists the account's named tags and counts with
{"operation":"list"}. To tag existing files or folders, use for example
{"operation":"add","name":"Review","color":"#458bd8",
 "files":[{"root":"output","path":"report.pdf"}]}.
Add creates missing tags. Remove detaches the named tag from the listed
items. Use mount-relative paths and up to 256 items in workspace or output.
Read Only permits listing and blocks edits. Use the shell for ordinary file
operations.

All three tabs support **List**, **Thumbnail list** and **Grid** views, remembered in this
browser. Images load only near the viewport. HEIC/HEIF images use compatible
JPEG previews. Audio files such as MP3 show embedded cover art; videos prefer
embedded cover art and otherwise show a video frame. Covers are static images,
without autoplay. Sources are removed when they leave view. Thumbnail metadata
has no retained cache after unmounting. Missing audio covers, other formats and
preview failures use file icons.
HEIC/HEIF uses a lazily loaded browser libheif WASM worker, selecting and
assembling the primary image including tiled photos. HEIC input is limited to
64 MiB and 64 million decoded pixels; previews fit within 2048 pixels and
thumbnails within 256 pixels. Audio/video artwork is parsed in workers through
authenticated byte-range reads with an 8 MiB metadata budget. Videos without
artwork use a temporary native player to capture a frame. Two preview jobs may
run, including at most one HEIC decoder, with a thirty-second total deadline.
Unmounting cancels work; worker heaps, video sources and blob URLs are released.
Content access reads original bytes and never starts ffmpeg/ffprobe. The separate
media-details endpoint uses bounded ffprobe header reads as described above. Downloads
retain original data, including when the visible preview is a converted JPEG.
All tabs virtualize rows with fixed heights per layout; Arrow keys and Home/End navigate
loaded entries. File-page caches expire after 30 idle seconds. Artifact/tool
results and final replies refresh the first page. A changed directory version
discards stale continuation pages; file-only events do not invalidate conversation history and refresh bursts
are coalesced over 100 ms. Manual Refresh clears the older pages. Directory listing keeps its
10,000-entry limit. Workspace and Outputs use `newest=1` to read modification
times before pagination. Name ordering can skip metadata outside the page
when native entry types are available.
`GET /api/sessions/:id/artifacts` accepts `limit` (1-200, default 50) and `offset`
(nonnegative), returning `items`, `limit`, `offset` and `has_more`. Ordering uses
creation time and ID descending. `GET /api/sessions/:id/messages?file_refs=1`
retains ordinary ownership checks and history pagination, while omitting feedback
and artifact enrichment already provided by the separate artifact page.
Chat uses `GET /api/sessions/:id/files/mentions` independently of the Files
panel. Start with zero `uploads` and `artifacts` offsets. Send the two returned
offsets on the next request while `has_more` is true, even for an empty page.
The optional `limit` accepts 1 to 50 and defaults to 20.
The Linux source benchmark in `tests/manual/README.md` runs only when explicitly
invoked; it is outside ctest, npm test and CI and does not add downloads to tests.
Only runtime artifact events register outputs; links in final Markdown do not
create new artifact announcements.
All local Markdown links/images and registered artifacts use the session-scoped
file manager protocol, including restored history. Relative links start at the
session workdir; previewed Markdown/HTML dependencies start at the file directory.
Absolute paths must resolve inside one of the user's mounts. HTML is sandboxed;
static local assets use authenticated file fetches without exposing tokens to
HTML. Dynamic fetch/module imports are not rewritten. Images, video and audio
use native authenticated browser reads without an 8 MiB cap. Video/audio load
metadata and byte ranges on demand and support seeking; available codecs depend
on the browser. Unsupported formats offer download. Text/HTML/Markdown previews
fill the available panel height. Source readers show complete files without chat
output folding or a fixed height cap, with their own vertical/horizontal scrolling.
Rendered Markdown keeps fenced code complete and scrolls as one document. HTML
fills its frame and scrolls inside it. Image/video players fit both viewport
dimensions, remain centered, and keep their original aspect ratio; audio controls
stay within the panel. File-manager images offer **Fit image**, **Actual size
(100%)**, zoom buttons, bounded pointer dragging/arrow-key panning and **Open
focused image view**. With the image viewport focused, **0** fits, **1** shows
actual preview pixels, and **+ / -** zoom. Pinch or Control-scroll zooms at the
pointer. Fit updates when the panel resizes; 100% retains actual preview pixels.
Focused view uses a modal dialog, keeps keyboard focus inside it, closes with
**Escape** or its close button and returns focus to the opener. Converted HEIC
100% describes the compatible preview, never the original resolution. A failed
preview offers **Retry preview** and keeps the original download available. Media content never forces the panel width, and resizing
retains playback. File headers and actions stay visible. Text/HTML/Markdown reads
retain the 8 MiB limit. HTML previews embed up to 64 local files, with a 32 MiB
limit including repeated references.
Downloads stream directly to the browser. Bearer-authenticated metadata sets an
HttpOnly, SameSite=Strict cookie restricted to that session's content endpoint
(Secure over HTTPS). Each read validates login and session ownership; other APIs
do not accept the cookie. Login tokens never enter file URLs. Web and API should
share an origin; custom FastCGI gateways must forward Cookie, Range, If-Range and
HTTPS. If audio or video stalls after playing for a while, check that nginx
honors `X-Accel-Buffering: yes` for media and has writable FastCGI temporary
storage. This lets the gateway keep reading while the player has enough data.
Keep session events unbuffered.

Directory pages default to 200 (maximum 500), with a 10000-entry
scan cap. Symlink traversal and special files are refused. Core is unchanged.
