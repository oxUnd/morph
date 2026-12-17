# Morph Web design system

Start with [the shared controls](../web/src/components/ui/) and
[the light and dark themes](../web/src/styles.css). Page code chooses content,
layout, state and behavior. The component owns its type, dimensions, focus
feedback and disabled appearance. When two callers need a new presentation,
add a named variant to the component and migrate both callers.

Use the shared 1px focus outline with a 1px gap. For bordered fields and
clipped controls, use `focus-visible:-outline-offset-1` to draw it inside.
Keep invalid borders visible by moving the outline outside. Avoid stacking
focus shadows on top of the outline. Selection and drop cues are separate.

## Choose a component

| Need | Implementation | Caller supplies |
| --- | --- | --- |
| Workspace bar | PanelHeader and PanelTitle | Heading level, title, actions and available width |
| Conversation panel switch | PanelToggle | Label, icon, open state, optional count, callback |
| Action or close | Button or CloseButton | Variant, size, accessible name and callback |
| Menu row | MenuAction | Icon, text, shortcut and selection behavior |
| Text, number, range, checkbox, file input | Input | Type, density, label and value |
| Long text | Textarea | Field or embedded editor, content height and editing behavior |
| Options | NativeSelect or CanvasSelect | Options, label and selection. Both use fieldVariants |
| Floating content | PopoverContent inside a Radix Popover.Root | Trigger, alignment, content and optional bounds |
| Native modal | Dialog | Label, contents, focus management and cancellation behavior |
| Alert or warning | Notice | Message, tone and recovery actions |
| File actions | files/FileAction | Icon, label, menu or viewer context and callback |
| Approval or question | chat/InteractionCard | Prompt, badges, controls, status and decisions |
| Spatial card | canvas/CanvasCard | Title, type icon, world coordinates and interactions |
| Floating Canvas editor or note viewer | canvas/CanvasSheet, CanvasSheetActions and useCanvasSheet | Position, dimensions, title, feature actions and dismissal |

Wrap a trigger in Radix's asChild controls when composing interactive elements.
CloseButton uses a button of type button and requires an accessible name. Keep
keyboard handling, permission decisions and async work in the feature.
CanvasTextarea owns collaborative composition and delegates rendering to Textarea.
CanvasSelect owns keyboard navigation, portal placement and the default model
option. The version comparison dialog uses Radix for its existing focus lifecycle.

## Dimensions and type

Measurements here assume a 16 px browser root. Theme sizes use rem so user
font preferences are respected. The workspace header is 60 px tall and its
title uses text-sm with medium weight. Public mastheads are 72 px tall.

| Button size | Height | Icon | Use |
| --- | ---: | ---: | --- |
| xs, icon-xs | 24 | 12 | Dense editing controls |
| compact, icon-compact | 28 | 14 | Secondary actions in cards |
| sm, icon-sm | 32 | 14 | Panel actions and compact forms |
| default, icon | 36 | 16 | Standard forms |
| lg, icon-lg | 40 | 16 | Primary form or playback action |

Toolbar and toolbar-icon use 24 px in a narrow panel and 32 px from 800 px of
panel content width. Compact buttons have a 36 px minimum on coarse pointers.
Use inline for links within prose, tile for the creation grid and hero for the
landing page action. Keep dense rows usable when labels expand or wrap.

Use text-caption for metadata (11 px), text-xs for compact controls (12 px),
text-detail for secondary reading (13 px), text-sm for forms and headers (14 px)
and text-reading for the transcript (15 px). The brand, page and display roles
are reserved for the wordmark and page headings. Register new roles in the
theme and the class merger in lib/utils.ts together. Use matched foreground and
background tokens for status colors. Black and white overlays are appropriate
on variable media, where the application theme cannot predict image contrast.

Canvas card titles use the shared world geometry in lib/canvas.ts. All card
types zoom together. Export and storyboard calculations use the same values.
Drag targets, image masks, media, timeline scales and SVG paths have their own
coordinates. Native buttons remain appropriate for these specialized surfaces,
interactive rows, disclosure controls and custom selection targets.

## Motion studies

The generation editor and note viewer share a 22 px corner radius, border,
shadow, theme colors and round action buttons. CanvasSheet owns the 360 ms
opening animation. useCanvasSheet animates an explicit expand or collapse
over 280 ms. Closing is immediate. Reduced motion skips both animations.
The note viewer uses Radix Dialog with CanvasSheet as its content for modal
focus management. The generation editor stays anchored to its card.

The Web build keeps both standalone experiments under `/labs/`. Open
[the original three variants](../web/public/labs/activity.html) or
[the five follow-up variants](../web/public/labs/motion.html) from disk.
On the local preview, use [A–C](http://127.0.0.1:5173/labs/activity.html)
or [D–H](http://127.0.0.1:5173/labs/motion.html). These pages use simulated
events and work independently of a signed-in session.

The live chat uses E. ToolActivityPreview renders the last two real calls,
using tool identity for row keys and a 240 ms fade with a 6 px rise on the
incoming row. Keep the previous step legible and update output without
restarting motion. Use the same interaction in child transcripts.

## Before merging

1. Run `npm test -- design-` in web for component behavior, source conventions
   and primary/destructive text contrast. The conventions scan production TSX,
   including new pages. They catch common direct overrides and duplicate native
   controls. Computed classes and arbitrary component equivalence still need review.
2. Run `npm run check` in web for type checking, lint, tests and production build.
   Build into staging when web/dist is serving a live workspace.
3. Check keyboard focus, disabled and error states, long labels, compact panes,
   touch targets and both themes. Inspect chat, files and canvas together. Zoom
   mixed source/result cards and check arrowheads, resize handles and exports.
   A passing DOM test does not measure browser layout.
