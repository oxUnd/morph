---
name: morph-usage
description: Help users configure, use, or troubleshoot Morph itself, including first-run setup, model adapters, thinking, CLI commands, recaps, tools, skills, MCP, scheduled tasks, and config changes. Use for Morph product questions, not ordinary tasks performed with Morph.
metadata:
  short-description: Morph usage and configuration manual
---

# Morph Usage

Ground answers in the manuals shipped with the skill's version. Use
`morph-fastcgi.txt` for FastCGI and Web questions and `morph.txt` for shared
configuration, models, tools and CLI questions. Resolve each manual relative
to the activated skill `dir`:

| Manual | Build/install tree | Source checkout |
| --- | --- | --- |
| `morph.txt` | `../../morph.txt` | `../../docs/morph.txt` |
| `morph-fastcgi.txt` | `../../morph-fastcgi.txt` | `../../docs/morph-fastcgi.txt` |
| `web-maintenance.md` | `../../web-maintenance.md` | `../../docs/web-maintenance.md` |

These paths are relative to the skill directory, not the process working
directory. For example, `<prefix>/share/morph/skills/morph-usage` reads the
manuals from `<prefix>/share/morph/`, while `<checkout>/skills/morph-usage` reads
them from `<checkout>/docs/`. Fall back to the matching file under `docs/` in
the working directory only when the skill-relative manual is unavailable.
Read the relevant tagged sections, not the entire manual. If no matching manual
is readable, state that limitation rather than inventing commands or settings.

For setup, model configuration (including model.audio / Seed Audio generation),
thinking, recap settings, process waits, or host automation, read
[references/configuration.md](references/configuration.md). It explains the
current configuration distinctions and gives a complete DeepSeek example.
When working in the source checkout, resolve discrepancies against
`config.toml.example`, `src/config/schema.c`, and the corresponding implementation.
Do not assume an older installed binary supports unreleased source changes.

## Routing

- For **Install Web…**, **Set Up Web…**, standalone Homebrew installation,
  **Start Web**, **Stop Web**, the Web Service panel’s **Edit Config…** action,
  automatic ports and logs, read `*morph-web-macos*` in `morph-fastcgi.txt`.
- Read `*morph-web-maintenance*` in `morph-fastcgi.txt` and `web-maintenance.md`
  when moving a Web workspace, repairing memory bindings, or diagnosing an old
  session that opens but fails with `operation not permitted` after relocation.
- For the **Updates…** check in Morph.app, Homebrew versions and local builds, read `*morph-quickstart*` in `morph.txt`.
- First run, onboarding, and the macOS launcher’s terminal settings (remembered choice of Kitty, iTerm2 or Ghostty, with a Kitty single-window profile, remembered config, native path chooser, system file sheets and grouped Keychain credential form): `*morph-quickstart*`.
- Config paths, database storage, sections, keys, and models: `*morph-config*`,
  `*morph-models*`.
- Testing local image generation, mock vision checks with `img_qa` and video tools with mixed references uses
  `*morph-models*` and
  [local media testing](references/configuration.md#local-media-testing).
- Named text/image/video/audio options (`models` keys, per-key tables,
  inheritance, complete connection selection and saved runtime model_key):
  `*morph-model-options*` and [named model options](references/configuration.md#named-model-options).
  CLI `/model` (`/m`) opens the Text tab. Left/Right switches model types and
  collaboration Mode. Up/Down highlights a choice and Enter applies it.
  `/model image|video|audio` opens the corresponding tab.
  `/model <type> <key>` selects the complete saved session
  binding; `--default` resets it. `/model status` and `/model list [type]` remain
  available during a turn. `/model mode` retains Normal/Ultra collaboration.
  `/model raw <id>` and legacy `/model <id>` keep current-connection semantics.
  The CLI preserves the connection across renames and session switches for
  this run. Vision has no alias picker. Use the full list for reference limits,
  editing controls, output presets and available unit cost estimates.
  Canvas model choices come from these configured options; no raw model entry.
  Media calls with `model_key=""` choose the original configured default;
  omission outside Canvas retains the session binding.
  Choices show aliases/default, with the exact model and provider below the field.
  Canvas menus match the selector width, can open above near the bottom edge,
  and support keyboard navigation.
  Generation parameters use model-specific presets and recommended defaults;
  audio target lengths are approximate, and audio has no image size control.
- For new music, speech, sound effects or ambience, use the configured
  `audio_gen` first. Instrumental music needs no dialogue. See
  [Seed Audio generation](references/configuration.md#seed-audio-generation)
  and `*morph-model-audio*` for configuration, references and editing guidance.
- CLI media, playback, video recovery and scripting use `*morph-cli-media*`,
  `*morph-tool-recovery*` and [CLI media and recovery](references/configuration.md#cli-media-and-recovery).
  Repeat `/attach <path>` before a message. Use `/attach --clear` to discard
  pending files and `/render <path>` to play local audio or video with mpv.
  In interactive chat, Ctrl+T shows recovery guidance under the failed call.
  A failed `-p` exits nonzero, including with `--events json`. Check the
  `tool.recovery` event before deciding whether to retry.
- Resuming history with a different model or provider: [Resuming with another model](references/configuration.md#resuming-with-another-model).
  Turn messages, history and token totals commit atomically. History repair
  rejects stale proposals if history changes concurrently.
  Cancelling history preparation leaves stored history unchanged.
- For commands, [Tab completion](references/configuration.md#interactive-command-lists),
  session switching, [empty conversations](#empty-conversations)
  and clipboard shortcuts (macOS Ctrl+Cmd+V, Windows Ctrl+Alt+V for images),
  see `*morph-cli*`.
  Interactive `/help`, `/ext list` and `/skill list` use compact flat lists;
  use `/help <command>`, `/ext info <name>` or `/skill info <name>` for details.
  Results have a two-column inset; `/help` keeps aliases beside full command names.
  Help is alphabetical, with no category headings or counts.
  Tool and skill rows show a status circle, name and description without repeated state words.
  Long names widen the name column when room remains for the description.
- Markdown rendering and links: `*morph-cli*`. Native chat file links open the
  sidebar relative to the session workspace; links in previewed Markdown resolve
  relative to that file. Terminal-managed OSC 8 clicks depend on terminal support
  and its opening gesture; Morph supplies the workspace as their base directory.
- File previews: plain text (including `.org`) wraps Chinese and other text;
  syntax-highlighted code and Markdown source support horizontal scrolling.
  Files without a built-in preview (binary or non-UTF-8 content, or files above
  the 32 MiB preview limit) open with the operating system's default application.
- Missing shell variables, credential filtering, or MCP environment forwarding:
  `*morph-environment*` and [Child environments](references/configuration.md#child-environments).
  Check the execution target before recommending settings. Never print credentials.
- Tools and filesystem or shell permissions: `*morph-tools*`.
  For package cache errors, missing Conda directories, or SDK and AI tool
  access, see `*morph-package-paths*` and
  [package manager directories](references/configuration.md#package-manager-directories).
  Footer permission refreshes must allow a new message to start; policy changes
  retain their active-work restrictions.
- Provider concurrency and rate limits, uncertain submissions and content review use
  `*morph-tool-recovery*` in `morph.txt`. For Canvas status and recovery
  controls, see `*morph-web-canvas*` in `morph-fastcgi.txt`.
  Follow the [adapter's recovery policy](references/configuration.md#cli-media-and-recovery).
  Check the failed phase first. A reference upload can allow `prepare_again`.
  Keep an accepted video ID for collection and check provider results after
  a download failure. Correct only the rejected setting and keep the prompt.
  Group independent outputs in one Chat batch or use `plan` with
  `command=reserve_media` before generating in stages. Continue independent
  work after a refusal. For `endpoint_closed`, try each allowed compatible
  model once and stop when exhausted. Reconfigure and rerun only failed
  Canvas cards. For rate limits, retry only refused calls at a slower pace.

  For a known ceiling see [Tool concurrency](references/configuration.md#tool-concurrency).
- Process wait ranges and `exec.max_wait_ms`: `*morph-tools*` and
  [Process wait budgets](references/configuration.md#process-wait-budgets).
  Asynchronous notifications do not suspend process output/exit collection.
- Suspected stalled downloads or job progress monitoring: `*morph-monitor*` and
  [Independent monitors](references/configuration.md#independent-monitors).
  Monitor both stalls and sustained low throughput before long waits, renew ended
  watches while needed, and confirm old writers have exited before changing
  approach. Verify the resulting artifact or installation before claiming success.
- AppleScript/System Events errors or explicit host execution: `*morph-tools*`
  and [Host execution](references/configuration.md#explicit-host-execution).
- Dynamic JavaScript tools: `*morph-dynamic*` and
  [Dynamic tool permissions](references/configuration.md#dynamic-tool-permissions).
  They follow the shared permission policy and process sandbox on all frontends.
- Tool queue limits, GPU contention or timeouts: `*morph-concurrency*` and
  [Tool concurrency](references/configuration.md#tool-concurrency).
  Use the registered tool name and check both the group and tool limits.
- Local video depth extraction: `*morph-vid-depth*` and
  [Depth videos](references/configuration.md#depth-videos). Check that the
  optional `vid_depth` package is installed before offering extraction.
  On Canvas, use **Depth** or drag a video's output to blank space and choose
  **Extract video depth**.
- Skills, CLI skill list, $name completion, agents/morph.yaml, MCP, or extensions: `*morph-skills*`, `*morph-mcp*`, `*morph-exts*`.
  Configure extensions by manifest name under `[ext.plugins.<name>]` (`enabled`)
  and `[ext.plugins.<name>.config]` (typed overrides of manifest defaults).
  Changes require restarting Morph; disabling skips loading package code.
  Ext installation displays declared permissions; accepting installation trusts
  the package. Externally installed packages are already trusted. Session
  Ask/Auto/Full/Read Only presets do not gate ordinary Ext execution or native
  host services. Video transforms require session-authorized input and output.
  Executable extensions keep their own manifest sandbox; native declarations
  describe trusted host code, without providing OS isolation.
  `/mcp list` shows server states and errors; `/mcp info <server>` shows metadata.
  The footer MCP status opens a floating connection panel above the chat;
  see [MCP connection status](references/configuration.md#mcp-connection-status).
- Checkpoints and rewind: `*morph-checkpoints*`.
- Lifecycle hook configuration and trust: `*morph-hooks*`.
- FastCGI deployment, public/workspace home and brand navigation, Web sign-in and account setup,
  Web Settings and interface language, light/dark themes, storage boundaries, SSE concurrency, hidden-tab recovery, Canvas image reuse during navigation and submission checks, Web Working indicators, collapsed execution process, elapsed time
  and scroll following, grouped display of rapid Chat updates, process details on first expansion,
  a single shimmer when work starts and a live Working timer,
  inline reasoning, tool prefaces and reflections with icons and expandable text,
  a persistent Working summary through Plan creation/updates until turn end,
  a two-step preview with a muted previous call and a gently fading new call,
  wrapped Chat code fences, scrollable tool parameters with hanging indents, click-to-pin and keyboard dismissal,
  in-place output and result updates while the process is collapsed,
  immediate model-content streaming outside the process without simulated typing,
  input/output flicker, Web feedback bubbles, delivery confirmation and queue cleanup, Stop completion restoring normal Send,
  concurrent sessions, Web titles generated by the shared runtime model-summary job,
  Canvas task-intent naming without reference metadata, manual-name protection,
  sidebar date groups, server-side title search across all owned conversations,
  loading older conversations, renaming and
  deleting chats, collapsible navigation and **Show chat** beside Canvas,
  desktop divider dragging and minimum widths for conversations, Chat, Canvas
  and Files, compact controls for narrow chat/file panes,
  [interactive HTML cards](references/configuration.md#html-cards) from workspace files,
  pasted source and Chat's `add_html` operation (`*morph-web-canvas-html*` in
  `morph-fastcgi.txt`), session creative canvases (frame resizing, movement and drag-to-group,
  floating selection toolbar, **Duplicate**, **Rename** and editable card names in **Properties**,
  **@** card search and input connections in Create, the floating editor and
  Properties, selection shortcuts and prompt focus, port connections,
  automatic layout, folding, storyboard grids, PNG splitting
  and merging, **Generate with references** for a single connected draft
  from multiple cards, the selection's shared **+** port, numbered reference
  ordering by drag, arrow keys or menu, and model reference limits,
  **Create edit** covers the board and toolbar, follows the Morph theme
  and keeps Chat available. Search media, edit captions, transform clips,
  adjust color, mix audio and export MP4 locally. **Show empty tracks**
  reveals spare tracks. Use **×** or Esc to return to the canvas.
  **Save project** creates a reusable .morph-cut.json file card.
  Keep the original session media available for **Open edit**,
  **Create** opens a floating bar (+ for references, up arrow or Enter to send),
  sends the brief and references to the owning Chat. Chat uses the brief,
  conversation and canvas to infer unspecified output types and quantities.
  It queues one card per task or requested alternative through Generate.
  Specify when one output should use another as an input. Chat waits for
  required inputs and can run independent work in parallel. Check the
  connecting arrows for actual dependencies,
  the **Create** menu opens image, video, audio or text settings,
  output-specific prompt hints and a floating editor, **Add references** from
  uploads, session files or board cards, draft retention while adding files,
  expandable **Media limits** and output summaries in **Creative settings**,
  floating editors for **Ask Agent** instructions, video depth settings
  and local FFmpeg processing of selected versions (drag sound onto video,
  choose **Replace audio**, check Picture/Audio and click **Process**),
  **Extract frame** with preview and frame stepping, **Trim video** with
  timeline handles and selected clip playback,
  Properties for locked and shared cards, input ordering, linked settings and version review,
  per-conversation canvas zoom and pan, card dragging and location, Fit all, pinch zoom
  and focused Control/Command zoom shortcuts,
  right-button drag to pan, right-click menus and continuous trackpad
  panning across cards and connections,
  linked video duration and image/video aspect ratio with manual overrides,
  per-clip and combined input duration checks, **Trim a copy** for long videos,
  queue and generation indicators, one-time generation effects and elapsed time in the current view,
  Web agent assignments before execution and expandable **Original instructions**,
  Canvas prompt history, reference previews and **Locate on Canvas** in Chat,
  automatic dependency reuse, canvas_dependency_pending, floating workflow progress and alerts,
  locating cards from workflow details, step errors, unverified results,
  review refusals and blocked dependencies in the workflow bar,
  Chat prompts and step navigation,
  collapsible generation controls, proportional image and video card heights and compact controls,
  clickable reference-name navigation, bounded expandable lists,
  Dagre dependency layout through Tidy layout or one canvas_apply layout operation,
  stable sibling/page order and optional explicit reading order through node_ids,
  shared input and output ports per card edge, matching export arrows, guarded inspect/disconnect,
  card search by name/content/ID, view-only branch focus and matching exports,
  revision from chosen results, single-result preview or two-version comparison with Swap versions, Details and X/Escape close,
  rendered Markdown text results/reviews and original-source inputs,
  an expandable note viewer independent of canvas zoom with Markdown source editing and copying,
  explicit finals/deliverables,
  paged canvas inspection and typed atomic operations with retry/undo records,
  frames/groups, Chat-owned workflows and existing multi-agent parallel generation,
  cross-session/tab canvas copy/paste with media ownership transfer, frozen upstream
  references or recursive workflow copy, preserved groups/versions and one-step undo,
  direct or delegated generation, automatic input binding and result recording,
  exact tool/parameter/provenance guards, per-variant duplicate prevention,
  delayed media verification, approval attribution and individual branch retry,
  unambiguous hard arguments and atomic late-result rejection after cancellation,
  recursive frame run scope and reference-only exact selected-version Chat context,
  per-branch/global Stop with frozen run scope, incomplete-step retry and unrelated-node editing,
  configured text aliases on spawn_agent, seeded variants, synced personal/board templates,
  image-editor tool strip, zoom/pan, region handles and keyboard adjustment,
  Add/Subtract brushes with undo, crop ratios and asymmetric expansion previews,
  independent Annotations tool with numbered regions, per-region directions,
  click/draw/keyboard placement and local instruction/geometry undo, one Chat-owned
  unified edit and overlap-aware rectangle-union pixel protection,
  in-editor Chat progress/results, comparison and retained-result continuation,
  frozen-source image previews/digests with capability-filtered configured models,
  deterministic region/mask compositing and normalized-orientation requirements,
  synchronized comparisons, SVG/multipage PDF/media ZIP,
  WebSocket relay deployment, operation replay, Yjs note and prompt editing,
  offline drafts, selective undo, drag previews and viewer access,
  atomic revisions, sharing/comments,
  invalid_arguments, tool parameter validation and Canvas pagination,
  canvas_inspect/canvas_create/canvas_apply, retained_by file dependencies,
  canvas_plan/canvas_run,
  canvas_cancel for one branch and canvas_result for explicit selection,
  batch generation, canvas_run_busy and continuing after a direct result in the same turn,
  view=models, model_options, unsupported card settings, Remove old ratio and retry limits,
  blocked retries after copyright, real-person or other policy review,
  one-time confirmation, pending video jobs, vid_gen list and resume,
  uniform card titles, diagonal resize handles, automatic panning when a pane
  opens, shared panel headers, the Canvas icon's saved content indicator,
  per-conversation Files and Canvas visibility,
  responsive toolbar controls, right-side file-manager previews, Create and Add menus,
  blank generation cards, floating card editor, center-cropped image and video
  thumbnails with full-frame hover previews,
  read-only Markdown previews for text references, zoom-independent prompt and
  controls, workflow templates and floating Generation settings,
  contextual selection/properties, right-click actions, draft context, autosave, retry
  editable zoom percentages, fixed magnification steps,
  and undo/redo; `*morph-web-canvas*` in `morph-fastcgi.txt`),
  agent reports, current-session files and shared file browsing,
  paged list, thumbnail and grid views, virtual rows and thumbnail resource release,
  server-backed file tags and the Web `file_tags` tool, selection, copy, cut,
  paste, drag transfers, dragging files onto Canvas to create file cards,
  shared Files, Chat and Canvas upload progress, pause, cancellation and
  resumable video uploads after reload, inline folder creation and rename,
  in-panel Trash and tag confirmations, restore and undo,
  full-height source readers, viewport-based Sugar High highlighting, creation/modification timestamps,
  media previews that fit the panel while preserving aspect ratio,
  native image/audio/video streaming, seeking, playback stalls and browser codec limitations,
  aligned prompt/reply text and borderless user-message backgrounds,
  server-ordered messages, elapsed-time process disclosures,
  localized tool names and type icons, functional Exa/DeepSeek labels,
  complete agent IDs, one row per invocation, asynchronous lifecycle updates, result-only details
  and generated-file ownership/indentation,
  floating session plans without a full-width reserved row, live task check marks
  and completed/total progress, compact collapsed plans close to the composer,
  independently anchored Latest messages beside panels with width-based collision avoidance,
  user-controlled expansion preserved through completion and pending interactions,
  immediate native plan creation and progress updates without refreshing,
  plan updates and completion kept in the Plan component instead of the feed,
  pending questions and approvals visible below collapsed execution summaries,
  Markdown question/choice display with unchanged source values in answers/storage,
  readable approval status labels across live requests, recovery and resolution,
  the Web Jobs list, floating running-job counts and retained process output,
  the Web Agents roster, independent read-only child execution feeds,
  child URLs, browser Back/Forward navigation and returning without extra history entries,
  chronological execution/feedback boundaries, event replay deduplication,
  cross-page transcript order and loading earlier messages,
  intermediate-output file links, response copy/quote/share,
  server-persisted helpful/unhelpful ratings, title editing, compact image/video/audio/generated-file cards,
  compact named media links in Markdown tables instead of inline cards/players,
  inline audio playback without autoplay or preloading, file actions below
  the player, shared audio file-manager previews with actual
  duration/sample rate/channels/codec and playback retry,
  visible actual dimensions/aspect ratios and video duration/FPS/codec/audio details
  shared by reply cards and file-manager viewers, compact viewer metadata/actions,
  image fit/actual-pixel zoom/pan, focused viewing with Escape/focus restoration
  and separate preview/header-read retries,
  lazy WebP thumbnails, thumbnail size limits and cache troubleshooting,
  Chat video posters and Canvas video duration badges,
  backend-owned artifact/message associations,
  the **Generation prompt** action for copying prompts and retrying generation,
  **Use in message** on file cards, in previews and on Canvas,
  thumbnail rows in sent questions, Chat image and video hover previews for inline @ tags, picker results, attachments and history,
  **+N** attachment overflow and **Mention a resource** at the caret,
  session uploads and registered outputs in the default @ picker, older uploads and manual directory browsing,
  public response snapshot links, copied attachments and share revocation,
  unified morph-file:// and morph-canvas:// references, @ file/card/frame/canvas/template
  mentions, named input attachments and restored feed references without model JSON,
  **Ask Agent** instructions and versioned input links in Chat and history,
  HEIC/HEIF previews and embedded audio/video covers in thumbnail lists,
  clipboard image pasting, Chat paperclip and drag-and-drop media editing,
  **Attach all originals**, direct file uploads and cumulative storage quotas,
  resizable image crops, shared upload and Canvas video previews,
  frame stepping and video time-range clipping,
  user roles, admin invitations, ledger-backed total/per-user token statistics,
  date filters, daily token trends and annual activity heatmaps
  and Web actions: `*morph-fastcgi*` in `morph-fastcgi.txt`
  and [FastCGI configuration](references/configuration.md#fastcgi-web-adapter).
- Scheduled work and delivered results: `*morph-tasks*`.
- Context, compression, recaps, memory, or credits: `*morph-memory*`.
  `/memory` loads asynchronously; Esc closes it during loading, and R retries
  a failed load without leaving the panel.
  For missing past tasks or an `invalid encoding` error in an older SQLite
  database, see the legacy task details in `*morph-memory*`.
  Manual `/recap` preparation keeps the composer editable during session loading.
  Already incurred usage remains recorded when a turn is cancelled.
  Memory writes require the latest user's evidence; reassess authorization when
  a concurrent input makes that evidence stale.
- Config validation and active-config changes: `*morph-config-validate*`.
- Terminal input, tool link focus, IME commits, mouse/trackpad scrolling: `*morph-troubleshooting*`
  and [Terminal input diagnostics](references/configuration.md#terminal-input-diagnostics).
  Use **F12 → 5 → i** to self-test; compare `NT_DISABLE_KITTY_KEYBOARD=1 morph`
  for IME issues. Missing protocol replies alone do not establish a disabled setting.
  On iTerm2, include long phrases, Space/Enter/arrow-key commits and Option-composed
  characters; verify both the composer and typing from a read-only pane.
- Errors: `*morph-troubleshooting*` and the relevant model/tool section.
- Hanging tests and suspected deadlocks: `*morph-troubleshooting*` and
  [Concurrency diagnostics](references/configuration.md#concurrency-diagnostics).

## Answering

- Answer in the user's language with the smallest useful command or TOML edit.
- Identify the active config. Default: `~/.morph/config.toml`; `-c <path>`
  overrides it. Do not edit the default when a different active path is known.
- Prefer the first-run wizard for a missing config. It uses append mode, keeps
  completed answers in scrollback, and puts technical fields in Advanced settings.
  Use `morph setup` to reconfigure an existing file. For model settings only,
  `morph setup -c PATH --model-patch FILE` validates and merges TOML with a
  backup. See [First Run](references/configuration.md#first-run). Restart to
  load the change. Use `/config` for timeouts, polling and concurrency limits.
- Distinguish text, vision understanding, image generation, video generation,
  and optional audio generation.
  Configuring one does not automatically configure the others.
- Use the Web workbench to select image regions. For direct `img_gen` edits,
  pass 1–8 `regions` with pixel bboxes on image#1 and prompts. Select guides
  under Reference images. The source counts against the model limit. Use `reference_images` even for one file.
  Put style in `prompt` and select a configured alias with `model_key`.
- Check [image sizes and corrections](references/configuration.md#image-sizes-and-corrections)
  for `img_gen` size errors. Correct each locally rejected call independently.
- Check [reference limits](references/configuration.md#reference-limits) for the
  active model or requested alias before preparing files. Keep every selected
  input when changing models and resolve overflow before running.
- Image generation and edits use network idle timeouts. On timeout or a
  failed image download, check the provider before resubmitting. An image
  may already have been generated. See [image timeouts](references/configuration.md#image-timeouts).
- For Seedream-to-Seedance portrait references, use the original PNG/JPEG file.
  Generate new characters independently by default. Share style in words.
  Even a style-only reference makes the result image-to-image. Preserve
  requested references and Canvas bindings.
  Volcengine image and video requests preserve its bytes and metadata; reference
  images are not reduced to the requested output size. Check Ark's same-account,
  supported text-to-image model and 30-day rules; see
  [Model Roles and Adapters](references/configuration.md#model-roles-and-adapters).
- For interrupted video generation, use `vid_gen` with `{"action":"list"}`
  and then `{"action":"resume","task_id":"TASK_ID"}` in the original chat
  with the same video model. Do not submit the prompt again. Local cancellation
  may leave a remote job running. Only queued/running renew the idle window.
  In the CLI, `/video-jobs list [key]` asks Chat to call `list_video_tasks`.
  `/video-jobs resume TASK_ID [key]` asks for collection through `vid_gen`.
  Both use text model tokens. Verify the returned task ID and tool result.
- For Seedance reference videos, `vid_gen.reference_videos` accepts local MP4/MOV
  paths (up to 64 MiB) or HTTP(S) URLs. Local paths use workspace read permissions,
  then upload original bytes through Ark Files with the selected video connection.
  URLs pass through unchanged. No video Base64 fallback or extra TOS setup.
  Recipes keep original paths; uploads are deleted when safe, otherwise expire
  after approximately one day. Seedance 2.0 clips should be 2–15 seconds, at most
  three videos and 15 seconds combined. See the configuration reference for the
  upload lifecycle and live verification script.
- Treat `adapter` as the wire-protocol selector, not another model/provider name.
  Keep provider-specific fields scoped to the selected adapter.
- Do not invent model IDs, capability support, token limits, or prices. Preserve
  a user's deployment/endpoint ID; setup defaults and hand-written defaults can differ.
- Use `api_key_env` in examples. CLI users export it before launch. The macOS
  app combines terminal and Web config names in one **API Keys** form and
  checks one Keychain item's name metadata. **Save Keys** saves edits.
  **Start Web** loads matching keys before starting FastCGI. Restart Web
  to apply changes. Upgrading from per-key storage requires re-entry. It never
  reads or changes the old `morphctl.*` items. On Launch, it reads the bundle at
  most once and passes required keys in memory; the terminal helper never queries
  Keychain. Keep signing identity stable across updates. Setup also permits a
  hidden key saved in the local config. Never echo real keys.
- Separate `/recap` (a user-facing catch-up) from `/compress` (context reduction).
  Focused idle sessions skip automatic recap polling; pending manual recaps still
  receive updates.
  Neither thinking previews nor recaps require inventing a separate model setting.
- Explain the actual HTTP status and provider detail when available. A 400
  protocol/config error is not evidence of a network outage or a reason to keep retrying.
- During main/sub-agent turns, eligible connection failures before response/output
  reconnect indefinitely at 5, 10, 20, 40, then 60-second intervals. The activity
  region above the input shows `Reconnecting` with a countdown; Esc cancels. HTTP 429/5xx and auxiliary
  model calls retain finite retries; partial output uses finite safe continuation.
  `retry_count = 0` disables all automatic retries and stream recovery.

## History navigation

The top row pins a one-line question only after the original question
has scrolled completely above the viewport. If the original remains visible,
the header collapses so the question appears once. Following output selects the
latest turn's original question; scrolling selects the turn at the top of the
conversation viewport. Additional input within a turn does not replace its
question. Long or multiline questions are clipped with an ellipsis. Switching
sessions and restoring history preserve the corresponding questions. Empty
conversations hide the row, and very short windows keep input and footer first.
The pinned row preserves the prompt arrow and full-width gray chat-question
background, with no extra title prefix. No-color mode keeps the arrow without color.

Back to bottom occupies a separate normal-background row above live activity.
The bottom dock orders its four regions as Back to bottom, activity, input, and
a single-line status bar. Empty regions collapse. Activity grows upward while
input and the status bar remain anchored at the bottom.
Live and restored sub-agent mail is grouped with a successful mailbox wait when
available: Finished waiting lists returned agent paths and elbow-line rows show
short report previews. Ordinary messages remain updates, not completed tasks.
Show details and Hide details toggle full envelopes. Explicit human input stays
a user message.

The editable composer uses a separate prompt marker beside the text field.
The outer input view paints the full gray background, including the marker
column on continuation rows; child views inherit that background.
Wrapped input aligns with the text field. The placeholder reads
`Ask morph anything...` in an empty conversation and
`Ask morph anything, or / for commands` after the first message.
It is never submitted.

## Empty conversations

The interactive CLI opens with the version, workspace and model. At startup
and after `/new` or `/n`, type a coding question directly or click a suggestion
under **Try asking**. Click `?` on the right of the status bar to open Tips
with `/help`, `/resume`, `/skills` and `/agents`. Clicking a suggestion or
command fills the composer for editing. Press Enter to submit.

Press Esc to dismiss Tips and keep your draft. Click `Ctrl+K` next to `?`
or press Ctrl+K to search keyboard shortcuts. The status bar hides the
Ctrl+K hint below 60 columns and the Tips button below 24 columns.
The keyboard shortcut remains available.

The session confirmation stays near the composer. On short screens the
examples scroll with the conversation. The first message hides the examples.

## Multi-agent CLI

`/share` exports the latest answered parent turn. Only human messages appear as
YOU; received sub-agent mail and hook feedback are labeled entries in the
collapsed execution process. Child transcripts and forked history are not appended.
New records have explicit provenance; old untagged steering is treated as agent
mail only when it matches the complete mailbox transport header. An explicit
user source always remains a human question.

Session restoration context, compaction checkpoints and system-origin prompts
are not human questions and are omitted from the export. A user-authored request
to continue after restoring remains part of YOU. Loading a session with `/resume`
does not itself create a user message.

The `Working` label has a repeating gray-to-white sweep driven by TUI animation.
No-color output remains steady.

Only the first live activity row has a status marker. Its label changes for work,
agent/background-job waits, retries/reconnection, commands, cancellation, approval,
and questions. Agent summaries, jobs, scheduled tasks, queue previews, session
naming, recaps and MCP connection progress follow in the same activity region.
Category summaries use independent gray `  └ ` elbows aligned with the `W` in
`Working`. Items beneath a category retain the same elbow and indent two more
columns. Rows without a category keep their original position. No additional
status circles or connected spines are added.

Queue previews are single-line and bounded, with overflow counts. Background job
counts follow the label (Background · N running · /jobs), as queued message
counts do. Waiting command
previews use at most 80 columns. Inspect /jobs for omitted monitor events,
output gaps or truncated lines when [partial output] appears. Short terminals
retain summaries before details and compact summaries when needed; input padding
shrinks before editable rows. Scheduled-task counts appear in activity and refresh
while idle. The status bar stays one line. At extremely narrow widths, keep the
permission preset visible before reserving space for the session hash.
Click a live agent path to open its feed;
`/subagents /root/name` opens the same feed by command. K targets the current
child turn. Refresh after a stale or missing turn warning. Check the requesting
agent, source turn and reason on approvals when supplied.

Esc returns to bottom first when that button is visible, then applies queued input,
then interrupts current work/background waiting. Hints reflect this priority.
Approvals, questions, confirmations and selectors temporarily replace the input
region while retaining the draft and status bar. Completion restores focus.
Completed/failed/cancelled receipts stay in history; ongoing background activity
remains live after the main turn finishes.
Model-mode and permission selections apply on the command worker while the
composer remains editable. Their status snapshots do not reserve turn management
or make a new message fail as busy.

## Editing the Active Config

1. Inspect the current config and prepare a minimal edit to the requested settings.
2. Explain the target path and change. Honor authorization already given for that
   exact change; do not add a redundant conversational approval step.
3. Use an authorized file-editing tool to make the change, preserving unrelated
   sections and comments. Honor shared write permissions and any denial.
4. Use `config_validate` with no arguments to check the active file after editing,
   or pass `path` for another config file. Complete TOML can be checked with
   `content` before writing. The validator is read-only and reports legality;
   it does not create backups, apply settings, or test network connections.
5. Report validation errors and warnings. A changed config requires a normal Morph
   restart; a successful check does not mean startup state was hot-reloaded.

When changing `extra_body_json`, merge the requested fields with the existing object.

If Kitty, iTerm2 and Ghostty are all missing, Install Kitty… runs
`brew install --cask kitty`. Check Again must find a supported terminal before
Start Session becomes available. Existing supported terminals are reused.
The session page's Terminal dropdown lists installed terminals and immediately
remembers the selected app for the next launch. An unavailable remembered choice
falls back in Kitty → iTerm2 → Ghostty order; a single terminal needs no choice.
Ready details and session startup use the selected terminal.

For the macOS launcher’s New Configuration… template and built-in TOML editor, see
[configuration](references/configuration.md). Keep API keys in Keychain. The launcher’s Move Configuration to Trash… menu action moves configs to Trash
after confirmation and preserves saved keys.


The macOS Quick Setup checks Homebrew, Morph, a supported terminal, Python
and the Web controller asynchronously. **Install Morph & Web…** installs both
default packages in Terminal. **Skip Web** remembers a CLI-only setup.
With an existing CLI, **Install Web…** installs the missing Web package.
Finish in Terminal and click **Check Again**. See `*morph-web-macos*` for
standalone installations and separately managed services.
After success and configuration/key inspection, the completed setup page slides
left to New Session in the same window (crossfading with macOS Reduce Motion).
Failed checks stay on Quick Setup. Click Ready to inspect and copy
selected paths or refresh the checks. Discovery follows the account's interactive
login-shell PATH, with Homebrew directories as fallbacks. Checks, config inspection
and launch share the same environment snapshot; shell startup has a 10-second
deadline and failure shows a retryable environment error. Bash follows its normal
login-profile rules rather than sourcing .bashrc unconditionally. See
[configuration](references/configuration.md) for installation, PATH resolution,
explicit --binary overrides and safe --preview-setup demonstrations.
