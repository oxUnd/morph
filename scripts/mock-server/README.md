# Morph media mock server

Run Morph’s image, vision and video tools locally with Python 3.9+ and FFmpeg with
the gradients filter and libx264. No pip packages or provider keys are needed.
Run the commands below from the repository root.

## Offline regression

```sh
python3 scripts/mock-server/test_server.py
python3 scripts/mock-server/test_agent.py
```

The second command requires ffprobe and a FastCGI build. Pass the binary
path as an optional argument if it differs from `build/bin/morph-fastcgi`.
The test starts a disposable FastCGI instance, a scripted text model and a
media server on private local endpoints. It uses a fresh home, config,
database and output directory. It sends one chat turn through the real
runtime, sends the `img_gen` poster to `img_qa` once and checks that the
scripted planner receives a simulated pass before calling `vid_gen`.
A second video request uses both the poster and the first clip.
It checks submission order and count, matching SHA-256 hashes, upload cleanup,
task IDs, polling, download and video format. The script supplies the tool
decisions. Use a real text model to evaluate autonomous planning.

## Interactive development

```sh
python3 scripts/mock-server/server.py
```

In another shell, check the server and set the **dummy** key in the environment
that launches your development client.

```sh
curl -fsS http://127.0.0.1:9900/health
export MORPH_MOCK_KEY=mock-only
```

Create a **separate** test configuration. Keep the desired text model and
replace the complete vision, image and video sections, including named options, with
[media.toml](media.toml). Start a fresh session with
`build/bin/morph -c /path/to/test.toml` or set `MORPH_FCGI_CONFIG` for a
separate development FastCGI instance. Use a disposable database and output
directory for development. Morph can still log estimated usage for mock calls.

**Cost boundary** — only requests routed to the local server are simulated.
Real text, audio, other model aliases and external tools can incur
charges. The mock rejects unknown routes, external image URLs and keys other
than `mock-only`. It has no upstream. Keep it on loopback and use trusted
fixtures only. The offline regression is the simplest fully local option.

For example, ask the agent to create a poster, check it with `img_qa` and
then animate it. The mock returns a fixed **Mock vision QA: PASS** for valid
image questions so the planner can accept the test card without regenerating
it. It performs no visual inspection or OCR. Pointing `[model.vision]` at a
real provider can send the test image to that provider, incur charges and
lead to retries when the provider describes the test pattern.

The server prints JSON lines with submission IDs, models, prompt hashes,
reference hashes, generated image hashes and video status. Compare the
`image.sha256` value with the vision and video submissions' `references` lists. A locally
generated test card gives a reproducible visual input for the zoom clip.

## Fault injection

```sh
python3 scripts/mock-server/server.py --scenario failed --queue-delay 1 --video-delay 2
```

| Scenario | Behavior |
| --- | --- |
| `success` | PNG, simulated vision pass and silent H.264 MP4, the default |
| `busy-once` | First valid submission to each generation or vision route returns 503 |
| `rate-limit` | Every generation or vision request returns 429 |
| `blocked` | Simulated provider policy rejection, HTTP 400 |
| `failed` | Image succeeds, video task ends in failure |
| `stuck` | Video remains running until the client cancels or times out |
| `download-error` | Generated asset URLs return 404 |

Defaults are `--image-delay 1 --queue-delay 2 --video-delay 6` in seconds.
A video can take longer if local encoding takes more time. Set `--port` to
change the listener and update all three API bases accordingly. Ctrl+C stops the
server and removes its temporary files. Task IDs last for this process only.

## API coverage

The mock accepts paths under `/api/v3`, `/v1` or the root. Generation, vision and
polling requests use `Authorization: Bearer mock-only`.

- `POST /chat/completions` accepts a user question with text and inline PNG,
  JPEG or WebP `image_url` parts. It returns JSON or, with `stream: true`,
  Chat Completions SSE ending in `[DONE]`. Text-only chat and tools are rejected.
- `POST /images/generations` returns one PNG by URL or `b64_json`.
- `POST /images/edits` accepts multipart `image` or `image[]` files.
- `POST /files` accepts a multipart MP4 or MOV reference with purpose `agent`.
- `GET /files/{id}` returns the active reference URL. The URL is an opaque
  handle for this mock's video requests. The mock retains only a SHA-256 digest.
- `DELETE /files/{id}` releases the handle after generation.
- `POST /contents/generations/tasks` supports inline images and uploaded
  video handles in the same request and returns a task ID.
- `GET /contents/generations/tasks/{id}` reports queued, running and terminal states.
- `GET /assets/{name}` downloads a completed fixture.

Request bodies are limited to 32 MiB including multipart overhead. Compare
`references` and `video_references` in the submit trace with image and upload
hashes. The first inline image supplies the pixels for a 12 fps zoom. With
video references alone, the prompt and video hashes seed a test pattern.
The mock never fetches external URLs or decodes uploaded video frames.
Semantic editing, masks, transparency and audio are outside this fixture.
Use small inputs and restart between long test runs to clear assets.
