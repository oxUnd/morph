# Canvas layout browser regression

This opt-in runner renders the production Canvas components against synthetic
landscape and portrait images. It uses a separate browser context and mocked
API methods, needs no FastCGI server or account, and rejects unexpected backend
requests. It is outside CTest, Vitest and CI; Playwright is not an application
dependency.

From the repository root, install browser tools outside the application:

```sh
npm install --prefix build/canvas-browser-tools --no-save --package-lock=false playwright
build/canvas-browser-tools/node_modules/.bin/playwright install chromium
```

Start the fixture server in another terminal:

```sh
cd web
npm run dev -- --host 127.0.0.1 --port 5185 --strictPort
```

Run the regression from the repository root:

```sh
node tests/manual/check_canvas_layout_browser.mjs
```

Pass `--executable-path /path/to/chromium` to reuse an existing Chromium browser.
`--playwright-module /path/to/playwright/index.mjs` can select another installation.
`--url` overrides the default fixture URL at
`http://127.0.0.1:5185/bench/canvas-layout.html`.

At 1440 px and 900 px window widths, the runner checks image proportions, fitted
card heights, folding without media replacement or layout writes, updated
connection endpoints, zoom, proportional resizing, toolbar height and compact
version comparison. It closes version review with a real pointer click on X,
checks selection retention, and switches from a landscape to a portrait result.
Screenshots and measurements are saved under `build/canvas-layout-browser/`.
Ctrl+C stops the fixture server after the runner finishes.


For manual upgrade checks, open
`http://127.0.0.1:5185/bench/canvas-layout.html?upgrade=1`.
This enables synthetic server resources, creative settings, local crop uploads,
comparison controls and media exports. It keeps files/resources in memory and
explicitly rejects model execution. Test SVG/PNG/PDF/ZIP downloads, ZIP import,
brush/crop/expand selection and synced templates/history separately. This fixture
is for UI checks; real permissions and durable execution are covered by the
FastCGI integration suite. A missing browser surface is a validation gap, not a
passing visual regression.
