# TUI application directory conventions

Morph CLI uses the companion `nothing-tui` library. Its root owns the
Application and its lifecycle. Organize the entire executable by application
responsibility, including commands, configuration and noninteractive modes.

```text
<application>/
  AGENTS.md                    optional scoped development rules and verification
  main.c                       process entry and bootstrap
  application.c, .h            Application subclass, composition and lifecycle
  application_internal.h       optional implementation conveniences
  models/                      shared application data and model operations
  pages/                        page controllers, navigation and modal interactions
    <feature>/                 cohesive multi-module feature, when needed
  components/                   application-specific reusable components
  commands/                    local command parsing and action dispatch
  services/                    use cases, persistence and asynchronous jobs
  adapters/                    external runtime, protocol, input and media bridges
    <integration>/             interfaces grouped by external responsibility
  presentation/                formatting, styles and output policies
  assets/                      application-owned static assets, when needed
  CMakeLists.txt               explicit sources and framework dependency
  README.md                    module map, entry points and extension guide
```

Create directories only when they have content. Small examples may keep one `main.c`.
Avoid a second `ui/` subtree with another Application beneath the real app.
Do not use generic `core.c`, `init.c` or `run.c` modules as mixed ownership buckets.

## Ownership and dependencies

- `main.c` parses process arguments, prepares logging and selects an application
  operation. Application owns its state, runtime handle, execution modes, workers
  and teardown. It embeds `struct nt_application` first and uses that same
  base for initialization, run/step, presentation and shutdown. Noninteractive
  modes may leave the terminal framework uninitialized while using the same app.
- Pages compose views, keep editing/navigation state and bind semantic actions.
  Each presented page embeds `struct nt_view_controller` first and owns its
  page-local state. Resolve the host with `cli_application_from_controller()`
  while attached. NT takes ownership on acceptance and releases the page after
  its views retire. Modal pages inherit `cli_application_panel_class` so the
  enclosing command finishes after the page applies its result.
- Compose components with the NT builder, native controls and observable state. A custom view embeds `struct nt_view` first.
  Each component module constructs an NT view or composes native controls.
  Reusable state bindings and text-output policies live in presentation. Rendering,
  key handling and local interaction state belong here; business actions go
  through page bindings or services. Shared margin/padding behavior follows the
  [NT layout guide](https://codeberg.org/oxund/nothing-tui/src/tag/v0.1.0/docs/guide/layout.md).
- Measurement and formatting callbacks calculate sizes and cache derived text;
  they must not set native view text, styles, visibility or component state.
  Containers may probe several widths before choosing an allocation. Publish
  derived content only from layout at the arranged content width, and skip
  publication when that width and the content have not changed. Footer geometry
  must be measured independently of its currently published visibility. Repeated
  measurement must leave an idle application's frame unchanged. The pinned NT
  dependency also bounds synchronous state, transition, layout and display
  retries; a nonconverging view returns `NB_ERR_STATE` through normal application
  teardown instead of spinning indefinitely.
- Models carry app data and operations on that data. They do not depend on the
  Application, pages, widgets or external runtime callbacks. Services apply use
  cases to models and the opaque runtime facade; workers submit owner-thread
  events rather than mutating views.
- Adapters translate external events, protocols and input into app actions.
  Readline integration belongs in `adapters/input/`, not in a page or framework
  implementation. Configuration validation/storage belongs to services, while
  its wizard and controls belong to pages.
- Presentation owns text/Markdown/HTML formatting and output policy. Commands
  dispatch pages or services; they never start a second event loop. The app owns
  the loop, page presentation and terminal restoration.

The chat page composes a fixed `components/turn_question` at the top, a scrolling
feed, and one `components/chat_dock` at the bottom. The page owns a per-session
index of borrowed user-message anchors for original turn questions. The question
component selects the latest anchor when following output and binary-searches
the anchor positions against the viewport top when browsing history. Same-turn
steering messages, agent mail, hooks and slash commands do not create anchors.
The header yields while the original question text remains visible. Visibility
uses the viewport height before reserving a header row, so crossing a boundary
does not cause repeated show/hide layout passes. History restoration uses
persisted turn IDs; legacy messages without turn IDs
start individual turns. The top row collapses in empty or space-constrained views.

The dock owns four sibling regions in fixed order: Back to bottom, activity,
input, and status bar. `components/activity` owns its primary header and bounded
summary/detail groups; activity never belongs to the composer. Only the primary
header carries a status marker. The input slot switches between the input-only
composer and a panel while preserving drafts. It allocates the active child's
actual viewport rather than clipping an editor measured at its natural height.
The status bar remains visible while a panel is mounted. Dock measurement and
activity measurement are read-only; actual allocation and compact detail selection
belong to layout at the arranged width.

The chat page mounts inline controls using `cli_chat_panel_mount`. A panel
builds its native views, identifies the control to focus and handles its
selection and completion. The model and permissions pages share
`components/selector`. Child threads use the same feed formatting as the primary
conversation through `presentation/messages`.

Model queries and updates use the command worker and runtime client. The selector
owns copied catalog labels and its callback data. A confirmed selection may wait
for its query worker to finish before handing off to the next command worker;
the UI never joins an unfinished query. Cancellation/shutdown releases a queued
selection. Read-only command availability during a turn is a registration policy
flag, shared by aliases, separate from the owner-thread execution flag.

Floating chat panels use `cli_chat_overlay_mount`. Their host has an explicit
higher sibling z-index than session feeds. A session switch can append a new
scroll view after that host, so insertion order must not determine which one
paints or receives pointer input first. The panel covers its rectangle while
the conversation remains visible outside it.

Prepare termination while the stopped framework is still initialized: stop new
owner-thread calls, cancel/join workers and detach wakeup producers. Then destroy
controllers and the framework, flush deferred output and release the app's
remaining resources. Borrowed app/page pointers must remain alive through their
callbacks. Import NT through public `<nothing/tui/...>` headers; the framework never
imports app/domain headers. Do not duplicate runtime initialization, turn
execution, persistence or shutdown in a frontend.

## Modules and naming

Each implementation includes its sibling header first and explicitly imports
other module interfaces it uses. `main.c` includes `application.h` first.
Application-internal conveniences own no function declarations or domain SDK
collection. Headers must compile independently as C and C++ headers.

Use an app prefix and semantic module name, for example `cli_application_run`,
`cli_feed_init`, `cli_composer_model_expand_copy` and `cli_turn_execute_prompt`. Do not
expose framework implementation layer names in application-facing TUI APIs.
Private functions/types/constants also carry their module prefix; a runtime
observer can use `cli_runtime_observer_*` to distinguish it from other observers.
Static linkage still applies to private functions. No compatibility forwarding
headers or aliases are needed for internal module moves.

List source files explicitly in CMake, grouped by the directory map. Move
interfaces, includes, tests and documentation together. Behavioral tests stay in
`tests/`; repository-specific structural checks enforce ownership across the
whole application, including commands and services.

See the [CLI application](../src/sapi/cli/README.md) for a full consumer and the
[customization sample](https://codeberg.org/oxund/nothing-tui/src/tag/v0.1.0/samples/customization/main.c) for a small one.
