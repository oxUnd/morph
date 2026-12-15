# Web layout audit

Use the [Canvas browser setup](canvas-layout.md) to install Playwright. Run
against a disposable local Morph instance with a test administrator, a new
session and at least one workspace entry. Give the session a short name and
include a long filename to exercise truncation. The browser opens Files and
Canvas, which can save panel preferences. Screenshots include visible account
and workspace data.

Set `TEST_AUTH` to the fixture bearer token and `SID` to its session ID in
the environment. Run from the repository root.

```sh
node tests/manual/check_web_layout_browser.mjs --url http://127.0.0.1:5173
```

Use `--executable-path` to select a local Chromium executable. For separate
local servers, `--api-url` redirects HTTP API requests to the fixture backend.
Use a dedicated test instance for live channels. The task card uses synthetic
output and does not run a model.

Each run captures English screenshots under `build/web-layout-browser/` for
390, 900 and 1440 px widths in both themes. Open `index.html` to compare the screenshots alongside
`report.json`. The command fails on incomplete scenarios, browser errors,
document overflow, button content overflow, missing textarea padding, nested
card scrolling, or suspected offscreen controls and clipped focus outlines.
It follows Tab until a repeated stop or 100 presses per state. Tab order,
visual balance, contrast and intentional clipping still need human review.
The audit is opt-in and separate from Vitest and CI.
