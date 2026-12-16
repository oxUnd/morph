# Morph Canvas generation editor

## Visual evidence

The source is the supplied `codex-clipboard-RqqRIK.png`, 2278 × 852 px.
At an estimated 2× density the crop spans 1139 × 426 CSS px and the dark
editor spans about 960 × 250 CSS px. The target is the editor below the
selected media card.

The implementation captures are in this session's Chrome inspection of
the [local workspace](http://127.0.0.1:5173/), in the light and dark
appearance checks. The native capture tool returned images inline without a
file path. The captures include surrounding private conversations, so they
are kept out of the repository. Reproduce the dark view by opening a
completed image generation card with one connected image at 66.72% Canvas
zoom. The final build loaded `index-Bb1743-q.js`.

The Chrome window spans approximately 4250 × 3008 physical pixels.
The visible workspace spans about 2500 × 1682 CSS px based on the measured
side panel widths. The effective page density is approximately 1.7×.
Measurements below divide by that factor independently of Canvas zoom.

## Comparison

- The board and Chat stay visible. The selected result sits above a single
  rounded sheet with a gap of about 14 CSS px. The Properties toggle stays off.
- In dark appearance the editor spans approximately 1633 × 425 physical
  pixels, or 960 × 250 CSS px. The upper-left thumbnail spans about 82 × 82
  physical pixels, matching the reference's 48 CSS px square. Expand and
  Close sit at the upper right.
- The prompt has no inner box. The bottom row contains the input picker,
  aspect ratio, dimensions, model and a circular arrow. Morph also exposes
  Revise for an existing result. The image card in light appearance without
  references shows its title in a shorter 212 CSS px editor.
- The video card exposes its original prompt, 5-second duration, automatic
  ratio, model settings, revision and generation actions. Its separate
  preview button is still available. No generation was submitted in the
  user's conversation.

## Findings and checks

No P0, P1 or P2 visual findings. The first pass covered the no-input state,
expansion, Escape, zooming from 66.72% to 50% and opening the settings menu.
The second pass covered the connected thumbnail and linked ratio in dark
appearance. The final browser state confirmed light appearance and 66.72%.
The final build animates both size and position on expansion. Reduced motion
skips the opening and resize effects. The live checks covered the end states.
Automated checks cover all four creation types, narrow panes, zoom-independent
sizes, keyboard submission, switching drafts and version-specific revision.

final result: passed
