# Web creative canvas

Research, requirements and verification, revised 2026-12-12.

Models are selected from the server's configuration, independently for text,
image, video and audio. The UI never accepts a raw model name. `GET /models`
returns the credential-free runtime `model_catalog`; steps store `model_key`.
The server checks configured choices before admitting any branch and switches
the complete resolved connection for each step. Legacy raw names and removed
aliases require a new choice. A catalog error disables the select with Retry;
changing output type clears the previous selection. Capability and price details
come from the selected entry, including provider/adapter overrides.

## Primary creative journey and acceptance

The canvas is a creative workspace. The primary journey is **choose references
→ describe a direction → generate → revise → compare → finalize**. The file
manager remains the place to browse all session files. A feature inventory or
passing unit tests alone does not establish completion of this journey.

All requirements below are P0 and must be exercised together in an integration
scenario, in addition to the existing persistence, permission and cancellation
checks. Existing documents and original media must remain recoverable.

| ID | Requirement | Acceptance scenario |
| --- | --- | --- |
| C1 | Start with an intention | The empty board and **Create** share a form for choosing the output type, writing a direction, adding optional references and generating. Use **Generate with references** for a multi-card draft, or **Create with Morph** in that menu for a brief. |
| C2 | Create in place | A creation step shows its editable direction, connected references, Generate/Stop and current result on the board. Workflow details show step errors. Advanced graph/settings controls remain secondary. Normal model permissions, quotas and approvals still apply. |
| C3 | Keep results with their step | A run producing several artifacts adds versions to its owning step. It does not add one visible standalone card per artifact. Re-running preserves previous versions and original files. |
| C4 | Revise a selected result | Select a version, enter a new direction and choose Revise. The selected file/text is explicitly included as input; the previous result and its prompt remain available. Ordinary regeneration reuses the step's original references. |
| C5 | Compare before choosing | Open version review, choose any two versions and compare media/text alongside their prompts. Choosing the current version updates downstream inputs and invalidates dependent completed steps. |
| C6 | Finalize explicitly | Mark a specific version as final. Final choices survive reload, remain stable when a newer run completes, and appear in a deliverables view with preview/use/download or text copy. Finalization does not imply provider quality approval. |
| C7 | Keep the board intentional | Ordinary chat artifacts stay in the file manager by default; Follow results is opt-in. Exact duplicate references (same artifact or root/path) are presented once. Known generated outputs on old boards are presented inside their owning step without deleting data. Distinct paths with unknown content identity are not silently merged. |
| C8 | Preserve the full journey | Integration uses the current server-run → Chat → child-agent/tool → result path for reference selection, multiple outputs, revision, comparison, current/final choice and reload; asserts draft preservation and no duplicate visible output cards. Also cover exact node/version identity, frame run boundaries, hard-parameter/provenance rejection, protected image pixels, independent branch cancellation, failed runs, changed references, shared access, removed outputs, import/export and narrow/keyboard operation. |

Text, image, video and audio steps follow the same version lifecycle. Comparison
uses readable text and the existing media viewer; unsupported/oversized previews
retain an explicit file-manager/download route. Version retention is bounded by
300 visible objects, 3,000 retained file records, 8 MiB of JSON and 300 versions per step. Limit failures
must retain completed files in the conversation and identify the recovery path.

## Product research

This is a comparison of publicly documented capabilities, not a measurement of
adoption or user satisfaction. No paid accounts or private projects were used.

| Product | Documented workflow | Implication for Morph |
| --- | --- | --- |
| [Lovart](https://www.lovart.ai/docs/edit-your-design/customize-your-canvas) | An infinite canvas with select/hand tools, multiple selection, resizing, quick edits, layers and generated-file browsing. | Navigation and direct manipulation should be familiar; working on an existing result must start with selecting it. |
| [FLORA Canvas](https://docs.flora.ai/editor/canvas) and [FAUNA](https://docs.flora.ai/editor/fauna) | Connected text/image/video blocks; selected nodes and explicit mentions provide context to an agent that creates and changes workflows. | The canvas should connect to the conversation. Workflow execution needs explicit inputs, dependencies and execution state. |
| [Freepik / Magnific Spaces](https://www.magnific.com/spaces) | A node canvas with uploads, text, an assistant, image/video generators and upscaling; reusable workflows and simultaneous collaboration. | Organize references and outputs together now; reusable pipelines and collaboration require separate execution and synchronization work. |
| [Adobe Firefly Boards](https://helpx.adobe.com/ca/firefly/web/create-mood-boards/firefly-boards/create-mood-boards.html) | Imported/generated images and video, artboards, arrangement and sampling images as style or composition references. | Gathering, comparing and reusing references is a core workflow, even before adding a node graph. |

Two complementary approaches emerge: a freeform visual workspace around a
conversation, and a connected workflow graph. Morph already has conversations,
media tools, authenticated file browsing and session-owned canvas metadata. The implementation combines a freeform board and an explicit dependency graph.
These requirements are product decisions inferred from the comparison, not a
claim of feature parity.

## Supporting capabilities

| Priority | Requirement | Implemented behavior |
| --- | --- | --- |
| P0 | A persistent workspace per conversation | Header **Canvas** action; chat beside the board when at least 760 px is available; board takes the available area on narrower layouts. Closing it preserves the mounted conversation and draft. |
| P0 | Navigate and compare alternatives | Select/hand tools, scroll to pan, Control/Command-scroll to zoom around the cursor, fixed zoom levels (15%, 25%, 50%, 100%, 200%, 300%), an editable percentage and Fit all. |
| P0 | Manipulate the board | Notes and file cards; Shift-click and marquee selection; drag headers to move; a resize handle; arrow-key movement/sizing; duplicate, arrange and remove. |
| P0 | Gather existing and new material | A paginated session-file tray, **Add to canvas** in file actions, upload picker, file drop and clipboard files. Existing references are selected instead of added again. |
| P0 | Continue creative work with the agent | **Create**, **Generate with references**, floating direction editor, Generate/Revise and version review implement C1–C6. **Use in message** remains a secondary bridge to the conversation; selection alone never starts a turn. |
| P0 | Preserve work | Debounced serialized saves, retry with local edits retained, reload restoration, account/session isolation and up to 50 undo steps in the current tab. |
| P0 | Keep original assets safe | Removing a card changes the board only. Media opens in the existing file preview and retains file access checks. |
| P0 | Recover layout data | Export a JSON layout containing notes, positions and file references. It contains no media bytes and does not grant another user access. |
| P1 | Optional result placement and provenance | **Follow results** is off by default and adds ordinary chat artifacts only when explicitly enabled. Workflow outputs become versions inside their step, without moving the camera. File cards retain available prompts, parent node and turn IDs. **Create variant step** connects a result to a new generation node and opens its editor. Reruns retain earlier files. |
| P1 | Richer organization and export | Named/nested frames, group movement/duplication/removal, locks, 16 px snapping, six alignment actions, clickable minimap, measured PNG/SVG export, multipage/frame PDF and media ZIP import/export. |
| P0 | Executable node workflows | Typed text/image/video/audio connections, model/style/seed/variant settings, reference intent, Chat-owned multi-agent execution, dependency reuse/invalidation, cancellation/recovery and local/synced templates. |
| P2 | Agent operations and collaboration | Typed inspect/apply/plan/run/result tools, revision-checked resources, independent-edit merging with rebased undo, offline drafts/project history, cursor/selection presence and authenticated sharing/comments/revocation. |

## Interaction and data contract

Conversation, agent-feed, canvas and file-manager top bars use the shared
`PanelHeader`: a fixed 60 CSS px single row with matching padding, vertical
alignment and bottom borders. Long titles truncate; title-edit failures appear
below the bar without increasing its height.

All items use one shared card frame: files, notes, generation nodes and groups
have the same 24 px world-space title bar, 10 px title text, type icon, selection
outline and drag/resize behavior. Full titles remain available on hover; drag
grips appear on hover, keyboard focus or selection. Images omit the redundant
IMAGE badge. PNG/SVG/PDF exports use measured card bounds and the same title dimensions and Bézier connections.
Connections choose facing left/right or top/bottom edges from the displayed card
positions and update during moving/resizing, without changing dependency direction.
Each side has at most one input and one output. A lone port is centered. When
both are present, the input sits above the output on vertical edges and to its
left on horizontal edges. Incoming lines meet at one arrow sized to fit the
smallest gap. Below 8 canvas units the lines reach the input without an arrow.
Exports use the same endpoints and curves.
**Add → HTML card** accepts linked HTML files, uploads and pasted source.
HTML file cards render a static sandboxed preview on the owner's conversation
canvas. **Interact** and **Expand** enable scripts in an isolated frame. Local
dependencies resolve within the page directory. Use **Open file** on these
cards or click any other file to open Files to the right of the canvas, both
in conversation and full-canvas views. Owners retain file browsing and file
actions; shared viewers/editors see only files referenced by that board, using
the exact-card endpoint. Shared HTML/Markdown files show source without fetching
other files. Closing the panel preserves the board and conversation draft.
Drag with the right mouse button on the board or a card to pan without
changing the selection or moving cards. Moving at least four screen pixels
starts a pan, even if you return to the starting point. Release without
dragging to open the menu at the original position.
Right-click a card for selection actions (duplicate, lock/unlock, remove, properties,
group/ungroup where applicable). Right-click empty canvas for a note/image step/frame,
uploads, undo/redo, tidy layout, select-all or fit-all. Creation uses the clicked
world position; duplication stays nearby and retains generation inputs.
Control/Command-D duplicates the focused canvas selection. Menus support
arrows, Home/End, Enter, Escape and owning-canvas focus restoration. Shift-F10 or the
Menu key opens them from the keyboard; Shift-right-click and text editors keep the
browser menu. Shared viewers can navigate but mutation commands remain disabled.

On the owner's canvas, **Create edit** opens a lazy-loaded Elah timeline
for a selection containing video or images. It covers the board and Canvas
toolbar, follows the Morph theme and keeps Chat and the pane divider
available. Hiding Canvas pauses playback and preserves the current edit in
the conversation view. The top-right **×** and Esc return to the board
after a prompt if the edit is unsaved. The editor resolves each generation
to the current output. The first visual sets the frame
size, bounded to 1920 by 1080 or its portrait equivalent. The main track
sequences visuals. Additional video and audio tracks support overlays,
voice, sound effects and music. **Show empty tracks** reveals spare lanes.
The main track shows the original audio waveform under its video clips.
Preview mute is local. Track mute and subtitle visibility affect exports.
Users can import and search media, drag clips, trim and split, edit captions,
adjust transform, color and volume, step frames, snap, zoom, undo and redo.
On narrow canvases **Media** and **Properties** toggle the side panels.
The playhead updates the transport independently of Chat and board state.

**Save project** uses the session upload service. A pinned file card points
to the new revision. **Open edit** reads the project and resolves its media
through the authenticated session file API. A project is a version 1
`morph.cut` document with a name, assets and a project. Each asset pairs an
ID with a file reference. `project.tracks` lists tracks in display order,
and `project.clips[trackId]` holds clips. Times are integer frames at 25 fps.
`startFrame` places a clip, `durationFrames` sets its length, and
`sourceStartFrame` offsets playback in the file identified by `assetId`.
Text clips store their caption in `content`. A file sent via **Use in
message** follows the normal Chat and file permission flow. When revising
a project, preserve source references and save a new .morph-cut.json file.

**Export MP4** uses the browser's WebCodecs encoder and WebGL 2 renderer.
It uploads the result through the existing resumable file queue, then adds
a separate video card. Closing releases the preview and session blob URLs.
The editor starts no generation jobs or independent conversations.

Shift-click the headers of two or more unlocked notes, files or generation
cards outside an active workflow, or marquee-select them. On your own canvas,
**Generate with references** creates one connected image, video, text or audio
draft and focuses the usual floating editor. **Create with Morph** in that
menu keeps the selection for a free-form brief. The dashed selection outline
has a shared **+** at screen scale. Drag it to an existing step to link all
sources in one edit, or to empty space to choose a new step. The toolbar
places new drafts beside the selection and clears occupied rows.

In an editable generation step, drag a thumbnail onto another, use the arrow
keys on a focused thumbnail or choose **Move earlier** or **Move later** from
its number. Positions count all input types together. The floating editor and
**Properties** share the same per-step connection order. Reordering keeps
roles and strengths, and invalidates the affected completed step and its
descendants. Use **X** to remove a reference. Model limits can block Generate
until you adjust the references or model. Creating the draft, linking and
reordering leave execution to an explicit Generate action.

The persistent chrome is one compact header. **Create** opens the direction form.
Submitting a brief asks Chat to honor requested output types and quantities
and infer missing details from the brief, conversation and current canvas.
Chat plans the outputs before deciding which cards need other cards as inputs.
A shared theme alone does not require a connection. Arrows show the planned
dependencies. Independent tasks can run in parallel.
For a specific output, open **Generation settings** in the bar and choose a type.
Write a prompt. **Add references** offers
uploads, **Session files** and visible board cards. The form retains its draft
when the first file arrives. Each batch adds the successful uploads to the
current selection once, including drops and files pasted into the prompt.
Remove a reference to deselect it without deleting its source. Both input
pickers identify generation cards by title or a short prompt excerpt.
The **Creative settings** summary gives size, duration and multiple-result
counts priority over long model aliases. **Model default** follows the selected
model's recommendation. **Generate** and Ctrl/Cmd+Enter in the prompt
require a nonblank prompt, finished uploads and valid reference counts.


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
whole second (11.96s becomes 12s) and matches image sizes within 3 percent.
Video follows the closest supported aspect ratio or the model default if
no ratios are listed. A manual setting takes precedence.
Choose another value or model if no match exists. Input clips use their actual
lengths. Each clip and each type's total must fit even with a shorter output.
For an oversized video, open Trim a copy, set start and length in seconds,
then choose Use trimmed copy. Local FFmpeg replaces only this reference.
The original stays on the board. Recheck the result before Generate.
Canvas checks saved inputs before starting Chat and checks again when a step
uses newly generated inputs. It never shortens an input automatically.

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
Chat workers skip reused steps. The server rechecks reused inputs at dispatch.
If canvas_run reports canvas_dependency_pending, finish the named dependency
before dispatching the downstream step again. A revision conflict requires a fresh
inspection of the board.

The floating workflow bar shows the current activity and elapsed time in
this view, including queue time. Multi-step progress counts completed steps.
On wide canvases the bar sits at the top right when shown alone. Expand it
and click a step name or its explanation to locate the card. Open Chat to
answer questions or review approvals. Success clears after three seconds.
Failed runs keep their details and offer a retry for eligible unfinished steps.

Video inputs and results fit the source aspect ratio once known. Resize the
card to scale the preview proportionally without cropping. Connections follow
the displayed card bounds. Videos show a play symbol and, when known, duration.
Use the play button to open the preview. In Chat, click the video thumbnail or Preview to
expand the player without autoplay. If no cover is available, the play symbol
still identifies the video.

Select a step and open Properties to edit its prompt and settings. Click an input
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
Each generation or task card keeps its result, status, stop button and version
controls. Click the card, press Enter on its header or use the chevron to
open the floating editor. The editor stays at screen size as the canvas zooms.
For Video depth, use it to change the input, resolution and time range.
Open workflow details for generation errors. Each reason appears under
the affected step. Click that row to locate the card. A failed attempt
leaves the preview and version controls clear.
Use the floating editor or Properties to locate an input. Locked cards and
shared views show settings in Properties, subject to edit permissions.
Hidden version-file references navigate to the owning generation card.

**Tidy layout** arranges the whole board; **Tidy selection** limits it to selected
groups. Both arrange by dependency
layers with Dagre 3.1.5. It reduces crossings, keeps groups together, respects
displayed image heights and leaves locked/running groups fixed. Fixed or
unselected groups are obstacles. Layout changes form one undo step; content,
versions and dependency directions are preserved. The browser computes on a
worker and rejects stale results if the board changes while computing. Independent
unconnected cards use a compact grid. Selecting a card emphasizes its connections
and dims unrelated ones. Each line remains independently selectable, even when
it shares a port. Exports include all connections.
**Find card** searches names/IDs, note text and generation directions/results;
choosing a match selects and fits its card. **Focus selected branch** shows selected
cards with their upstream inputs, downstream results and containing frames. It
does not pull in sibling branches through shared ancestors. **Show entire canvas**
clears this view-only filter; saved data, exports and execution targets are unchanged.
Connection arrows show dependency direction. Pointer or Enter/Space selection
opens endpoint navigation, role and intent-strength details. Disconnect is blocked
for viewers, locked endpoints and unfinished participating steps. Escape closes
details without changing the graph.
Equivalent neighboring cards retain document order, so pages with the same
connections keep their reading sequence. An explicit `node_ids` list also sets
the order of chosen units within each dependency layer.
Existing results start collapsed; new steps start expanded, and explicit choices
remain while mounted. Folding does not save transient UI state, remount previews
or cancel work. Image and video cards follow the media aspect ratio plus visible
controls instead of retaining a fixed empty media area. Folding, expansion and
media version changes update their measured height; connections, marquee bounds,
minimap and Fit use those displayed bounds. Measurements stay local and preserve
stored positions/widths; image and video resize handles scale width proportionally. Errors
and Stop stay visible; version review
and Generate remain available from the compact row. The canvas uses 10 px card
form text, 11 px panel/button text and 24 px mouse controls, with larger coarse
pointer hit targets. The floating selection bar is a single row with a no-wrap
count and icon actions when narrow; notes, menus, creation and properties follow
the same compact spacing scale with smaller corners and tighter padding. The shared
60 px panel header stays aligned with
chat and Files.
**Revise** includes the currently selected version as an additional
reference; **Generate again** uses the connected original references. **Versions**
opens a centered review dialog. One result has a single preview and no selectors.
With multiple results, choose two distinct versions or swap sides. Picking the version
on the opposite side swaps them. Narrow windows stack the result details. Review includes
source prompts, **Use this version** and **Mark final**. The compact review fits
within 736 px and the viewport, preserves image proportions and scrolls long text.
**X** and Escape close it without starting canvas selection/dragging.
A final choice is explicit
and remains unchanged by later runs. **Finals** lists those deliverables, with
original-file preview/download, text copy and use-in-message actions. Missing
outputs stay visibly unavailable. Full-canvas owner views link back to the
conversation for execution and approvals; shared members cannot execute models.

**Cross-canvas clipboard.** Select cards and press Cmd/Ctrl+C; Cmd/Ctrl+V pastes
into the same board or a different session/tab on the same Morph service.
Right-click offers **Copy**, **Copy with upstream workflow** and **Paste**.
The clipboard carries structured metadata plus readable text/HTML; normal text
selection and editing fields keep native clipboard behavior. Browser clipboard
permissions may affect menu actions; focus the canvas and use the shortcuts.

Copies retain Markdown source, titles, appearance, groups, relative geometry,
internal connections, configured model choices and all retained result versions.
New item/edge/version IDs are assigned. Running turn IDs and runtime ownership
are cleared; copying never executes a model. Subsequent generation uses only
the destination conversation's existing Chat execution path.

Omitted upstream dependencies become frozen current-result reference cards.
Long text references split into complete consecutive notes. Unfinished upstream
generations require **Copy with upstream workflow**, which recursively includes
their inputs and groups. Media is copied byte-for-byte into new private uploads
owned by the destination conversation owner; deleting the source does not break
these copies. Source read permission is rechecked when copying media, and shared
readers can transfer only exact retained source cards. Viewers may copy but cannot
paste. Shared editors can paste text-only fragments; new media requires the
conversation owner, matching existing upload permissions.

Paste uses the pointer location, or viewport center when the pointer is outside
the canvas. Repeated pastes offset by 24 canvas units and select the new cards.
The complete layout change is one Undo step; Undo retains uploaded bytes like
other uploads. Schema/capacity checks precede file copying. Missing/changed files,
permission failures and failed transfers leave the layout unchanged. Limits:
8 MiB clipboard metadata, 64 MiB per file, 128 MiB per transfer, and existing board
limits. Clipboard data contains references rather than embedded media bytes;
source files and service access must remain available until paste completes.
There is no cut/delete operation or new configuration setting.

Version metadata stays in the version-1 document: generation `versions` entries
have `id`, `prompt`, `created_at`, optional `turn_id` and exactly one of `file_id`
or `text`. `active_version` and `final_version` reference retained entries;
`output_ids`/`output_text` expose the current choice to downstream steps. File
items remain in the document for authorization/history but owned outputs are
collapsed into their step by the board view and raster export. Removing a file
makes its version unavailable; original bytes are never stored in layout JSON.
Old boards derive version entries from existing output IDs/provenance without
rewriting the saved document merely by opening it. Exact root/path or artifact
aliases are consolidated for presentation, without deleting distinct files.
An explicit **Duplicate** creates a pinned placement and remains visible;
deduplication targets incidental aliases rather than removing intentional copies.

After upgrading, refresh existing browser tabs before editing versioned steps.
The server rejects outdated clients that omit retained version arrays, preventing
silent history loss. Current clients use an explicit empty array for a deliberate
history reset (including undo); deleting a step remains an explicit board edit.

**Create** opens the Chat intent bar. Its arrow offers AI creation, blank image,
video, audio and text cards, and **Workflow templates** for saving or reusing
workflows. In the floating bar, **Generation settings** opens the form for a
specific output. **Add** offers uploads, session files, HTML cards, notes and frames. Selection actions appear only when items are selected.
Grouping, locking and alignment live in **More selection actions**. Node/file/
frame properties open beside the board on wide canvases and as a dismissible
bottom sheet on narrow ones. Closing properties retains the edit. New generation
nodes focus their prompt. Inputs are connected from the selected node's **Inputs**
section; the destination is implicit, with cyclic/self inputs excluded.
Long input labels truncate within the panel. Hover to see the input label.
Role, strength, percentage and disconnect stay within the panel width.
**Canvas options** contains Snap, minimap, following results, tidy layout,
JSON/media-package import and JSON, PNG, SVG, PDF and ZIP exports. Undo/redo remain available there on
narrow layouts. **Run** recursively expands selected frames into generation steps;
with no selection it targets all generation steps. Selecting only notes/files or an empty
frame disables primary Run, never promoting that selection to the whole board.
Its menu lists exact targets and connected dependencies, without promising reuse
until matching fingerprints are checked. **Run entire workflow** remains explicit.
On compact canvases, batch run and sharing remain available in Canvas options;
Create, Finals and Close stay on the single-row top bar.

- A board contains up to 300 visible objects, 3,000 retained file records and 8 MiB of serialized layout data. Historical unpinned output files do not consume the visible-object quota. Notes
  contain up to 20,000 characters. Fixed-size cards resize between 160×120 and
  2400×2400. Image cards resize between 160 and 2400 px wide; their displayed
  height follows image proportions and visible controls.
  World coordinates range from -100,000 to 100,000; zoom ranges from 15% to 300%.
  Zoom buttons choose the next lower/higher fixed level. Enter a percentage
  (decimals and an optional % sign are accepted), then press Enter or leave the
  field to apply; Escape cancels. Values outside the range use its nearest limit,
  while invalid/empty text restores the current value. Numeric/button zoom keeps
  the viewport center fixed.
- Click a note body to read Markdown at normal size in a window with its own
  scroll area. The board keeps its zoom and position. **Copy text** copies the
  original source. Locked notes and shared viewers support reading and copying.
  **Edit note** opens the source in the window and **Done** returns to reading.
  **Expand** and **Collapse** use the same controls and motion as the creation
  editor. Reduced motion skips opening and resizing animations. While reading,
  Escape collapses an expanded window or closes it at normal size. Clicking
  outside closes either size.
- Click an empty note or double-click a note header to edit in place. Escape
  or Command/Control-Enter leaves either editor. Edits autosave while typing.
  Typing within a one-second interval is grouped into one undo step.
- V selects; H or holding Space pans. Shift-click toggles selection. Dragging
  empty space selects a rectangle. Arrow keys move selected cards by one world
  pixel, or ten with Shift; a focused resize handle changes dimensions instead.
  Delete/Backspace removes cards. Command/Control-Z undoes; Shift-Z or Y redoes.
  These shortcuts apply inside the canvas, not the message composer.
- **Use in message** attaches named resources above the composer, with previews,
  types and removal controls. Frames stay one attachment and show their visible
  card count; the server expands their descendants when accepting Chat input.
  Generation references pin the selected result version. Missing retained files
  and oversized selections reject without partially changing the draft; empty
  frames and unfinished steps can be referenced as structure/direction. Existing
  text, quotes and attachments remain. Selection never sends or starts generation.
- Uploads use the existing authenticated file API and its 64 MiB per-file
  limit. Successful uploads remain on the board when another file fails; retry
  targets failed files only. Files can be images, video, audio or documents.
  Cards use the existing lazy thumbnail/cover renderer and full file preview.
- Layout edits do not execute models. **Run selected** expands frame descendants
  and executes dependencies first;
  **Run all** explicitly reruns all generation steps. Matching completed input
  fingerprints allow dependency reuse. Content/result changes invalidate dependent
  completed nodes; moving cards does not. Only the conversation owner can run.
- Chat is the only generation executor. Canvas starts a normal turn in its owning
  conversation, including an empty conversation. Process/tool events, approvals and
  cancellation use the ordinary Chat lifecycle. Canvas never owns an LLM loop or
  starts hidden runtime sessions. A single ready output can run in the owning
  Chat turn. Delegate independent branches and variants to fresh workers.
  Configured text aliases use spawn_agent with fork_turns=none and model_key;
  idle workers can receive followup_task for a fresh turn. Text claims verify the
  actual complete configured connection, including the configured default.
- Server resources retain the dependency plan, claimed steps, variant index,
  settings and exact chosen result. Chat binds each worker before the first
  model request and saves the verified output. The binding includes a structured
  required tool/parameter contract to the worker/turn. The normal inherited tool
  guard rejects wrong tools, changed or unselected hard-parameter overrides,
  raw-model substitution and unselected reference/mask inputs before provider calls.
  Duplicate JSON keys and mixed-case hard arguments, including nested duplicates,
  reject before execution. Media contracts always pass `model_key`, with `""`
  selecting the original configured default. Outside Canvas, omission preserves
  the current session binding.
  Media results require an approved tool-call ID and matching actual hard
  parameters as well as the claiming agent/turn/type. The board version and run
  progress commit atomically; cancellation that wins the claim revision check
  prevents a late result from being published. These tools never start models.
  Matching completed fingerprints reuse dependencies. **Stop this branch** interrupts
  its exact Chat child turn and cancels unfinished descendants using dependencies
  frozen in the accepted run. Readiness uses that same plan; later board-edge
  edits cannot broaden or narrow cancellation. Independent
  branches continue. **Stop entire workflow** interrupts the owning Chat turn and
  descendants, and is the explicit fallback for legacy root-owned work. Completed
  outputs remain. Unrelated properties stay editable while unfinished participating
  steps are protected. **Retry incomplete steps** submits only eligible unfinished
  targets through Chat. Browser close/reload does not stop Chat work. Identical
  request IDs replay accepted runs rather than starting twice; restart
  never launches pending Canvas steps independently. Interrupted Chat work needs
  an explicit retry. Explicit final choices survive new runs.
  Legacy runs without frozen dependencies cannot claim additional steps or use
  branch Stop. Already-owned results may finish; stop the entire workflow and
  start a new run for remaining steps.
- Canvas selectors share an inset chevron and consistent spacing across creation,
  comparison, workflow properties, quick tools, sharing, templates and export.
  Lists match the trigger width, normally open below and can flip above near
  the window edge. Long lists scroll within the available space. Arrow keys, Home/End,
  type-to-select and Escape provide keyboard access. Model choices show the
  configured alias (or Default model); the exact model ID and provider appear
  below the select. The creation panel scrolls as one surface when needed.
- Creative settings select configured models and model-specific presets rather
  than free-text size or numeric duration fields. Images offer recognizable
  square/landscape/mobile formats; video quality and whole-second length choices
  follow the selected model's limits. One result is recommended in a 1–8 result
  select. Audio has no picture size and explicitly labels its prompt-guided
  target length as approximate. Changing output type clears size and length. Video model switches preserve manual settings.
  incompatible saved values offer a reset and are rejected before execution.
  Style and seed are optional advanced settings. Each variant is a separate turn;
  seeded variants increment the seed. Seeds require the Volcengine image adapter.
  Roles (`reference`, `style`, `composition`, `subject`, `mask`, `first_frame`,
  `last_frame`) and strengths express reference intent. Provider/tool validation
  rejects unsupported hard parameters. The settings show a media-only cost/credit
  estimate when configured pricing, the configured model and explicit image pixel
  dimensions or video duration are available. Reasoning, retries and provider
  adjustments are excluded; no quote is invented for missing pricing.
- The **image editor** keeps Chat interactive and provides an editing-only work area
  with a tool strip, zoom/pan/Fit/100%, movable/corner-resizable rectangles, keyboard
  adjustment, adjustable Add/Subtract brushes, mask visibility and selection undo/redo.
  Local editing starts with an empty selection. Crop offers common aspect ratios
  and the actual PNG output size; precise percentages and configured models live
  in tool settings. Remove object uses the same selected-region inpaint contract
  with a removal instruction. The fixed footer submits to Chat and keeps the editor
  open for shared progress, branch Stop, retained versions, original/result comparison
  and continuing from a retained result. Closing does not cancel the turn.
- **Annotations** is an independent toolbar tool for 1–8 numbered rectangles with
  required directions. Draw a region, click to place a 10% × 10% adjustable box,
  or use **Add annotation** for keyboard-friendly placement. Region-list title
  buttons select and center their boxes. Focusing a direction field selects its
  region without moving the view. Geometry, deletion and per-region instruction
  changes enter local undo/redo; instruction edits group by focus. Common direction
  is optional. Displayed and submitted numbers follow list order and are regenerated
  after deletion. Overlap and nesting are allowed;
  the UI warns about shared regions but does not assign priority to contradictory
  directions. Split conflicting changes into separate edits when needed.
  One submission creates one edit step through the existing Chat runner, one
  provider request and one retained result. It does not start a Canvas model loop
  or execute the regions as separate generations.
- **Edit selected image** supports rectangle inpainting, a painted PNG alpha mask,
  local crop, expansion and background removal. Cropping creates a new uploaded
  copy. The editor captures the displayed concrete source file/version, rejects
  removed/changed source metadata and connects that file rather than a dynamic
  generation parent. The editor previews one frozen source download and binds
  its SHA-256 digest to the edit; changed source bytes reject before provider work.
  The provider and compositor then consume private copies of the same captured
  bytes. Its model choice comes from the selected version or file
  provenance and can only be replaced with configured catalog choices supporting
  the requested edit. Inpaint/expand require `supports_edit`; brush/expand also need
  `supports_mask`, and background removal needs `supports_background`. An unsupported
  inherited model requires an explicit supported choice, without silent substitution.
  Expansion starts with 25% padding per side; drag individual outer edges, choose a
  target aspect ratio or enter side percentages to prepare an exact source/mask pair.
  Rectangle edits normalize the provider candidate to source dimensions once and
  composite only the floor/ceil-bounded selected rectangle union. Alpha masks must
  match source dimensions: transparent pixels use generated content, opaque pixels retain exact
  decoded source RGBA and partial alpha blends the boundary. Rectangle/masked
  results are lossless PNGs at source dimensions, preserving protected pixels and
  the protected expansion source independently of provider drift. Unsupported capabilities
  and invalid masks reject before provider calls. Rectangle and brush-mask edits
  also reject nonidentity/malformed EXIF orientation with guidance to export a
  normalized PNG copy first. Browser crop/expansion already render normalized
  PNGs; background removal has no region-coordinate restriction. Originals remain. Brush masks/
  expansion are bounded to 32 megapixels; local crop retains the 4096 px capture limit.
  Numbered steps store `settings.edits` entries
  `{id,region:{x,y,width,height},label}` with percentage coordinates and consecutive
  string IDs `"1"`…`"8"`. Labels are nonblank and at most 2,000 UTF-16 units. This is
  image `operation:"inpaint"`, with one result and one frozen source; a legacy
  single `region` and mask inputs cannot be mixed into that step. Source dimensions
  and digest come from the editor. The server converts these entries into exact
  `img_gen.regions` entries with pixel-coordinate `bbox` and `prompt` fields.
  Reference images lets users select guides within the model limit after image#1,
  the frozen edit source. The claim guard binds these entries and passes the
  original dimensions and digest internally. The native tool combines
  all labels and optional common direction in one request and preserves every
  decoded source RGBA pixel outside their union, including with overlapping boxes.
- Version review includes selectable history and **Details** for recorded settings/tool parameters,
  synchronized image zoom/pan, a before/after slider and synchronized video/audio
  playback. With multiple versions it initially pairs the current version with another available version
  and uses one shared preview area. Text and unsupported formats retain the regular
  result/file previews.
- **Templates** retains the existing 20 browser templates and adds synced personal
  templates across the account's boards/devices, plus templates shared with this
  board's invited members. Synced templates use revision-checked updates/deletion;
  personal templates survive deletion of the originating board. File references
  still require access; reuse assigns fresh IDs and resets generated results.
  Editor-created templates cannot introduce new owner file references. Reuse under
  another file owner clears file inputs/results and prompts for new references.

## Persistence, sharing and API

A version-1 JSON document occupies one existing canvas record's `meta`, with
optional edges, groups and generation state. Existing P0 boards load without
schema/configuration migration. Unrelated legacy rows are preserved. Invalid
versions, duplicate IDs, dangling/cyclic graphs, cyclic groups and mismatched
connection output types are rejected rather than overwritten.

`GET /api/canvas/:session` returns the document, revision, role, members and
comments. `PUT` requires `If-Match: <revision>` (`0` for creation). The ORM
transaction compares the current raw document before replacement; stale writes
return 409 and missing revisions return 428. Legacy node POST/PATCH cannot
create or overwrite a canonical board to bypass CAS.

Saves debounce 500 ms and serialize snapshots, retaining edits made during a
save. Open boards poll every 1.5 seconds and synchronize on focus. Three-way
merges combine independent item fields; conflicting fields require **Keep my
conflicting changes** or **Use saved board**. Conflicts block saves/workflows.
Network errors retain local changes with retry. Undo/redo history is rebased onto
independent remote edits; only conflicting history entries are discarded. Undo
retains at most 50 steps and is tab-local. IndexedDB stores unsaved drafts by
account/session/tab (10 drafts per account/board) for recovery for up to 30 days, including a draft from a
closed tab when the current tab has none. A failed initial network load can open
that draft for editing; saving/execution waits for a server reconciliation.
Storage errors are visible. Revocation clears the open board and its current
recovery entry. Selection/viewport remain tab-local; unload warnings remain.
Authenticated presence advertises cursors/selections every 1.5 seconds and expires
at 30 seconds. This is board presence and revision merging, not a keystroke CRDT.
Project history retains the previous 20 saved snapshots; restore is an ordinary
revision-checked edit and remains undoable. Heavy off-screen cards are culled with
an overscan margin; selected/editing cards remain mounted.

Resource endpoints are `/api/canvas/:session/resources/{template,history,presence}`
and `/:resource`; writes use `If-Match`. History is server-written and unavailable
to viewers. `/plan` previews dependencies, `/models` reports configured media
capabilities/pricing, `/runs` submits/lists durable runs, `/:run` reads a run and
`/:run/cancel` cancels it: optional `{node_id:...}` targets one branch and its
unfinished graph descendants, while omission stops the owning Chat turn.
Invalid or unknown cancellation selectors return 400 and never fall back to a
global stop. Runs remain owner-only. Up to 32 recent run records,
64 synced templates per queried personal/board scope and 128 live presences are
retained; completed run records and expired presence are pruned. Resource scope
also has a 192 MiB aggregate bound. Conversation deletion cancels owning
Chat work and removes board-scoped records, while personal templates remain.

Owners invite existing accounts as viewer/editor using
`POST /api/canvas/:session/members`; role `remove` revokes access. Shared boards
appear at `/workspace` and `/canvases/:session`. Editors change layouts, notes,
nodes and connections, but cannot introduce a new owner file reference, alter
members or run models. Viewers can view/export and comment. Both can fetch only
exact cards at `/api/canvas/:session/files/:item`, which rechecks membership and
uses the existing confined owner roots. Sharing grants no chat history, normal
file-browsing endpoint or runtime-turn access. Next synchronization clears the
board after revocation; already downloaded bytes cannot be recalled. No anonymous
sharing. `GET /api/canvases/shared` lists invitations.

Comments use `POST /api/canvas/:session/comments` with `item_id` (empty for board)
and text. The server records author/time. Membership/comment writes are
transactional, limited to 64 invited accounts and 500 comments per board.

FastCGI registers `canvas_inspect`, `canvas_create`, `canvas_apply`, `canvas_plan`,
`canvas_run`, `canvas_cancel` and `canvas_result` through its runtime platform
callback (`src/sapi/fastcgi/services/canvas_tools.c`); other frontends omit them.
The authenticated numeric runtime/root conversation resolves through the ORM Web
mapping. Models cannot select another actor/session, and no legacy aliases are
registered. `canvas_inspect` returns paged `items`, `connections`, `runs`, `assets`, `models` or
`versions`, never a raw document. Pages default to 10 entries, at most 20. Text
previews are bounded; revision and pagination remain outside the entry array.
`node_id` selects an item or its persisted versions. Asset IDs come from this
conversation's registered generated files.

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

Chat, CLI and Canvas share the recovery checks in `*morph-tool-recovery*`.
Concurrency refusals go straight to Chat. Persistent rate limits return to
Chat after bounded backoff. A rejected generation parameter allows one corrected attempt.
An unchanged invalid request cannot run again. Access, credential or quota
failures require user action. Fatal errors stop automatic retries.

For uncertain delivery, check the original job before doing anything else.
Use vid_gen with action=list and the original model, then action=resume with
the saved task_id to collect it. A missing task ID does not establish that
submission failed. Check the provider. An existing job may still finish.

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

`canvas_apply` is a closed operation protocol rather than a JSON patch interface.
`configure` replaces a generation node’s settings, `set_group` assigns a frame
(or null), and `set_reference` updates an edge’s role and strength. These changes
use the same atomic revision and invalidation rules. `canvas_plan` previews a
revision-bound run.

Use `canvas_run` with `request_id`, `revision` and all target `node_ids`
together. For a new run use a fresh ID and the latest revision. After
`canvas_create`, use the returned revision and the actual IDs in `changes`.
For a run started on the board, copy the saved `request` unchanged, including
any `retry_of` or paired `revision_node` and `revision_version`. The server
reuses that run. One ready output with a matching model starts automatically.
Follow the returned `input` once. For parallel branches or variants, pass
`canvas_run_id` and `canvas_node_id` to `spawn_agent` for each ready step.
On explicit user request, the owning Chat turn can use `canvas_cancel` with
`run_id` and `node_id` to stop a branch and its unfinished dependents.
Independent steps continue. The tool cannot stop its own turn or the last
active branch. Use the page controls to stop the whole run. Never cancel
to recover from an argument error.
Chat records final text or verified assets automatically. For explicit
selection `canvas_result` records the executing turn's text or exact ready
artifact from an approved call with matching hard parameters. Chat's existing
agents provide parallelism and cancellation. Submit all requested targets
together. The last verified result and run completion commit atomically.
If another target is needed before the turn ends, record the direct result
with `canvas_result` and refresh the revision first. A `canvas_run_busy`
response gives the active run and the next action without starting new work.

FastCGI registers the Canvas fields and lifecycle callbacks with the built-in
`canvas_run` tool before Chat registers `spawn_agent`. The worker owns the
assignment for its initial turn only. Follow-ups do not rebind the step.
Registries without this adapter expose the ordinary spawn schema.

A single pending media output with one variant uses `dispatch=direct`.
Chat executes it in the owning turn. A second generation call for the same
run, node and variant returns `duplicate_submission` unless shared recovery
has a confirmed limit refusal for that exact call. The same owner may then
replace the refused call ID after contract, permission and revision checks.
Only the replacement ID can supply an artifact for that variant.
A new run is a separate submission. Check the provider job before retrying.
The existing run observer checks delayed assets for 60 additional seconds
using the original turn, agent, tool call and generation contract. It never
starts a generation. Approval cards identify the requester and matching
node when known. A missing association does not change approval policy.

Expand progress to retry one eligible branch. POST `/api/canvas/:session/runs`
with a fresh request ID, current revision, `retry_of` set to the failed or
cancelled run ID and `node_ids` selecting eligible targets. The server rejects a retry of a
blocked step or its dependents. Verified
dependencies are reused. Changed completed dependencies require a fresh
plan. Partially completed variants resume at the saved index if their
inputs still match. Poll the individual run by ID while active.

`canvas_apply` requires `request_id`, expected `revision`, and 1-50 `operations`. Supported
operations are `add_file`, `add_html`, `add_note`, `add_frame`, `add_generation`, `rename`,
`move`, `resize`, `set_text`, `set_prompt`, `connect`, `disconnect`, `remove`,
`select_version`, `mark_final`, `layout` and standalone `undo`. Each has an explicit schema;
raw documents, arbitrary changes, fabricated metadata and unknown fields fail.
The server assigns IDs, default geometry and recorded asset metadata. `add_file`
requires a ready asset from this owner/conversation. `add_html` resolves a readable
workspace-relative `path` such as `site/index.html` through the owner's file mount. Existing files/connections
are reused. Creation can bind `ref`; later operations resolve `@ref` to server
IDs. Display names apply to every card kind and survive UI parsing/raster export.
File summaries expose one referencing generation card in `retained_by`.
Move that card when arranging results. The server checks the final batch
against the previous board before recording history or publishing a change.
A file used by any remaining generation card, including an older version,
must stay in the document. This also applies to full board saves and collaborative
edits. Removing the file and all its owners together is allowed.

For dense boards, models should inspect once for the current revision and use
one `{"op":"layout"}` operation instead of emitting many coordinate moves.
Optional `node_ids` (1-300 IDs or in-batch `@ref` values) limits the selection;
`direction` is `right` (default) or `down`. Selected group members promote to their
outer frame. The response reports moved/skipped counts. Native calls and Web
workers use the same policy and pinned Dagre bundles; native QuickJS has a
5-second deadline and 128 MiB limit, without filesystem/network bindings.
The native adapter probes image headers under the authenticated roots with a
separate 5-second budget, reserving aspect ratio plus control space without saving
new heights. Only one layout operation is allowed per atomic batch, including
creation/ref batches. Its VM runs on a dedicated 32 MiB stack and is joined before
returning; no runtime objects are borrowed by its copied-input calculation.
Failures preserve the existing revision/document; retry and undo use ordinary
canvas command semantics. Bounds failures request a smaller selection.
Input/prompt/text/current-version changes invalidate dependent completed steps;
layout/naming changes do not. Removing frames detaches children; removing cards
cleans their connections. Other edits to locked/running nodes are rejected;
layout skips their groups. No operation changes original files, runs models or
changes sharing.

Preparation is isolated from persistence in `services/canvas_actions.c`.
ORM owns atomic CAS writes plus a separate `fcgi_canvas_commands` table, avoiding
pollution of the board snapshot. A transaction rechecks authority/revision,
commits the assembled document and request/result/undo record together, and
retains the latest 16 records per board. Identical retries replay the recorded
IDs/result even with the old revision; different arguments under the same ID
fail. Replays expose `current_revision` as well as the original committed
revision. Undo restores a retained batch's preimage only when its committed
revision still matches the board, preserving later edits. An undo is itself a
batch and can be undone. Records survive store reopen, expire after retention,
and are deleted with the conversation. Original assets are not in undo scope.

Missing Web bindings return `canvas_unavailable` with explicit stop-retrying
instructions. Other failures distinguish missing resources, invalid operations,
permission denial, reused request IDs and conflicts; operation indices are zero-based when
available. No part of a failed batch is saved. Full requires no approval callback;
Read Only denies writes, and Ask/Auto retain their shared review adapters.
No new configuration keys are required. The Web client's existing versioned
storage API and import/export still use full documents internally.

JSON export/import contains the whole layout/references without media bytes or
access grants (8 MiB limit). ZIP packages include actual authorized media and a
manifest; import validates all paths/sizes/entries, uploads media into the current
owner’s workspace and rebinds references. Packages are limited to 64 MiB per file
and 128 MiB of media; partial uploads remain in Files if a later upload fails.
PNG/SVG/PDF share measured card bounds, titles and connection geometry. PNG/PDF
support 1×/2×/4× resolution, fitting within 8192 px and 32 megapixels per page.
SVG embeds image bytes and retains vector text/connections; SVG source assets are
rasterized before embedding. Selection export includes nested group contents.
PDF can export one page per frame, ordered top-to-bottom then left-to-right, with
up to 300 pages/128 MiB. Non-image media remain labeled cards; image fetch/decode
failure aborts visibly. Temporary preview URLs are never persisted.

## Acceptance and verification

- [canvas-server-journey.test.tsx](../web/src/components/canvas/canvas-server-journey.test.tsx)
  exercises the current `workflow_api=true`
  reference → Create → `api.runCanvas` → owning Chat turn → polled board result
  path for text, image, video and audio. It verifies exact
  `revision_node`/`revision_version` arguments, comparison, current/final choice
  and saved-board reload while retaining the original Chat draft and attachments.
  Auto-collection is enabled and generated output files remain inside their
  generation cards. The test forbids legacy `submitCanvasPrompt`, direct
  `sendTurn` and real network calls. Native/API integration below verifies the
  actual Chat child-agent/tool execution behind this UI route.
- The compatibility journey is also exercised in `canvas-workspace.test.tsx` with
  ordinary runtime-turn mocks returning multiple real-shaped artifact records.
  It verifies selected reference propagation, revision input identity, comparison,
  explicit final choice, draft preservation, reload and absence of output-card floods.
  This compatibility-path mock alone does not validate the current server-run
  claim/contract path; use the current-path regressions and native/API dispatch
  integration below as well.
- Current server-run workspace tests cover exact same-name node/older-version Chat
  context, generated-image attachments, missing-result and 17-file frame atomicity,
  note/file run boundaries, nested-frame targets/dependency previews, unrelated
  property editing and incomplete-step retry. `canvas-selection.test.ts` covers
  reference identity, frame expansion and final/current distinction independently.
- Strict edit tests in [test_image.cpp](../tests/test_image.cpp) and
  [canvas-image-edit.test.tsx](../web/src/components/canvas/canvas-image-edit.test.tsx)
  cover unchanged decoded RGBA outside rectangles/opaque masks,
  partial-alpha blending, dimension normalization, invalid-mask rejection before
  HTTP, frozen-preview digest checks, source overwrites before/during provider work,
  rotated EXIF orientation and capability-filtered configured model choices.
  Numbered-region native regressions assert all directions in one provider request,
  edit-only adapters without mask support, exact outside-union pixels for
  overlapping/disjoint boxes, frozen-source overwrites, invalid-batch preflight
  and preservation of the unflagged sequential tool behavior.
  Numbered-step schema tests cover ordered IDs, nonblank labels, percentage bounds,
  required source identity, one result and incompatible region/mask inputs.
  UI regressions cover click/button placement, percentage bounds, eight-region
  limits, deletion/renumbering undo/redo retaining region instructions, required labels versus
  optional common guidance, and one pinned Chat-run submission without a mask or
  competing single region. The overlap helper distinguishes intersections from
  touching boxes. Browser acceptance also checks drawn regions, box/handle dragging,
  keyboard operation and list-title centering versus direction-focus selection
  while Chat remains interactive.
  Contract tests in [test_fastcgi_canvas.cpp](../tests/test_fastcgi_canvas.cpp)
  reject wrong tool/model/hard parameters, duplicate/mixed-case arguments,
  default-connection substitutions, cancelled late-result commits and mismatched result
  provenance through normal Chat tool dispatch; branch cancellation uses existing
  agent interruption and retains independent work using the accepted frozen
  dependency plan even after board connections change.
- `canvas-creative.test.ts` covers legacy projection, alias identity, text/media
  version retention, selected-output invalidation, missing outputs and limits.
  Native tests persist versions and reject invalid final pointers/duplicate IDs
  without changing the existing board. Shared comparison tests forbid broad file
  reads and mutations. Existing workflow cancellation/failure/conflict tests remain.
- Real runtime/tool-dispatch integration seeds a large multi-version screenplay,
  inspects bounded context, applies typed rename/create/connect operations, retries
  the batch and undoes it while preserving the entire retained history. Native
  tests cover trusted asset metadata, permissions, strict/atomic failure, duplicate
  concurrent requests, bounded retention and durable replay/undo after reopen.
- Web tests cover geometry, grouping, schema/typed graphs, conflict merges,
  dependency invalidation, PDF byte offsets, execution order, artifact provenance,
  cancellation while saving/running, deadlines and failed outputs.
- The opt-in [browser layout regression](../tests/manual/canvas-layout.md) checks
  fitted landscape/portrait cards, folding, measured connection bounds, resizing,
  compact toolbar/review dimensions and closing review with a real pointer click
  at 1440 px and 900 px widths, against isolated synthetic files and mocked APIs.
- Store/context tests cover reload, debounce, edits during saving, failure/retry,
  conflicts, account/session boundaries and atomic 16-file draft context.
- Workspace tests cover right-side file previews, original owner file access,
  shared exact-card reads, bounded file lists and clearing previews on revocation.
- Native tests cover atomic revisions, eight simultaneous first writers,
  membership/revocation, attributed comments, exact-card access and tool permission
  behavior in Full/Ask/Auto/Read Only, including missing review adapters.
- Real FastCGI API integration exercises model-dispatched read/update/read before
  opening the canvas UI, as well as authentication, stale/missing revisions,
  file confinement, non-owner history denial, sharing, comments, revocation and
  legacy CAS bypass attempts.
- Run `cd web && npm run check`; build `morph-fastcgi`, `morph-tests` and
  `morph-js-runner`; run `FastcgiCanvasTest.*`, `fastcgi_api_integration`, relevant
  runtime facade/turn-control tests and required source/ORM conventions.
- Deployment verification uses the existing localhost FastCGI/nginx service.


Upgrade verification adds native resource privacy/CAS/history, typed settings/group/
reference operations, explicit result selection and idempotent quota regressions.
The FastCGI integration submits an empty Canvas through Chat, holds two existing
Chat agents concurrently, verifies configured text connections, recovers a Chat
question through the main snapshot and checks cancellation with retained outputs. Frontend tests cover
portable media bytes/integrity/rebinding, multipage PDF offsets, measured geometry,
recovery under offline/account/storage failures, bounded IndexedDB retention,
rebased undo and delayed server acceptance. The opt-in fixture also accepts
`?upgrade=1` for local resource/edit/export controls with no backend/model calls.
Browser visual acceptance still requires a working computer/browser surface.

## Conversation naming

New Canvas tasks use the owning Chat conversation and the shared runtime model-title
job. Naming receives the selected creative prompts (including region instructions)
or the user's composer text before appended Canvas reference metadata. It does
not use `Canvas references` or the workflow execution instruction as a title.
The original message, node/version identities and references stay intact in history.
The title is persisted as the core session name; explicit/manual names take priority.
Existing legacy Web titles stay readable until the next task names the core session.

## Reference limits

The selected adapter in `src/models/adapters/` supplies family defaults.
`src/models/media/references.c` merges configured overrides and host capacities
from `reference_limits.h`. See [model architecture](models.md) for the flow.
Test each new family with and without a dated suffix. For an opaque
endpoint, set a per-alias `capabilities` table as described in the
[configuration reference](../skills/morph-usage/references/configuration.md#reference-limits).
The agent reads the active profile and named options, and the public model
catalog projects numeric controls without private instructions. Canvas counts
media edges except masks, keeps over-limit selections on model changes and
rejects invalid plans before starting Chat. The provider boundary checks the
actual counts again. **Media limits** in Create and Inputs shows the combined
count. Expand it to see all supported media types and duration guidance.
Selected clip rules and all excess counts remain visible when collapsed.
Identical video and audio rules share a line, with a separate budget per type.
Canvas validates durations and only trims a new copy on explicit request.
