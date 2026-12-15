# Manual file-manager benchmark

For the isolated Canvas layout and version-review browser regression, see
[canvas-layout.md](canvas-layout.md).

For a keyboard and layout audit of the local Web app, see
[web-layout.md](web-layout.md).

This benchmark is opt-in. It is not registered with CTest, Vitest or CI. Daily
tests use small synthetic fixtures and never download or scan Linux source.

Download and extract a Linux source archive separately, for example Linux 6.12
from `https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-6.12.tar.xz`, under the
gitignored `build/file-manager-benchmark/` directory. The benchmark only reads the
source; it does not build or execute it.

Build Morph with `-DBUILD_FASTCGI=ON`, then run from the repository root:

```sh
python3 tests/manual/bench_file_manager.py \
  --source build/file-manager-benchmark/linux-6.12 --serve
```

The runner creates an isolated Web/core store and workspace, hard-links 8,000
regular source files into one directory (copies if hard links are unavailable),
and checks all 40 directory pages for completeness, ordering and duplicate names.
It also registers 1,000 source files and 200 media fixtures for the Current
session tab, checking all 24 artifact pages for completeness and duplicate IDs.
If Linux has no PNG files, the image fixture is Morph's bundled
logo; the result records that source explicitly. When ffmpeg is available,
20 media fixtures use a generated one-second VP9 video and the other 180 use
images. Video thumbnails use static JPEG frames, without retaining video decoders
in the list. Native content requests authenticate through the normal session cookie
established by a Bearer-authenticated metadata request.

For the browser portion, run in another terminal:

```sh
cd web
MORPH_FCGI_ORIGIN=http://127.0.0.1:8765 npm run dev -- --host 127.0.0.1 --port 5178
```

Open `http://127.0.0.1:5178/bench/file-manager.html`. Test Current session, Outputs
and Workspace (open `linux-files`), in both List and Thumbnail list layouts, at
620px and 280px panel widths. Run benchmark loads the remaining pages, scrolls
down and back, and reports mounted row/media counts and the 95th-percentile frame
interval, plus the number of cached thumbnail metadata queries. This exercises
the production FilePanel and the real FastCGI API.

For automated browser checks, install Playwright outside the application and run
the separate manual runner while the two servers above are running:

```sh
npm install --prefix build/file-manager-benchmark/browser-tools --no-save --package-lock=false playwright
build/file-manager-benchmark/browser-tools/node_modules/.bin/playwright install chromium
node tests/manual/bench_file_manager_browser.mjs
```

`--executable-path /path/to/chromium` can reuse an existing compatible Chromium.
The runner checks all 12 combinations of tab, layout and width, validates final
file counts, observes actual media decoding and detached-media cleanup, captures
screenshots and records browser errors and JS heap size after collection. Its
results live under `build/file-manager-benchmark/browser/`. This runner is also
outside all default test commands; Playwright is not an application dependency.

Results are written to `build/file-manager-benchmark/results.json`; `--results`
can select another path. Browser timing is a local diagnostic, not a universal
latency guarantee. To run only the API portion and exit, omit `--serve`. Ctrl+C
stops the fixture server and removes its temporary stores and hard links. The
downloaded source archive/tree remain available for another manual run.
