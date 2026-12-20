# Model execution and adapters

The shared implementation lives under [src/models](../src/models). The
[sources list](../src/models/sources.list) is the build manifest. Public
entry points stay in the top-level headers.

## Ownership

Runtime builds default clients, aliases and child clients through
`model_configured_create`. A configured client owns its credentials and
model settings. `model_request_view_init` creates a short-lived view with
local overrides, borrowed transport and usage observers in `request`, and
an empty `result`. The source must outlive the view. Destroy only the
configured owner. A clone owns an independent credential and starts with
fresh observers.

[Agent tool selection](../src/agent/tool_model.c) resolves the active
binding, configured default, alias or allowed upstream ID. The recovery
check and executor use that resolver. Recovery identifies an endpoint by
its API base and effective model within the tool. A key, prompt or signed
URL must never be stored verbatim as a recovery identifier. Tool schemas
belong to Agent. Both layers share [tool descriptors](../src/tool_descriptor.h).

## Protocols

- `llm/chat.c` constructs the request from a codec snapshot. `llm/vision.c`
  prepares multimodal input and calls the same execution path.
- `llm/adapter.c` selects chat behavior. `llm/codec.c` chooses Chat or Responses.
  Codecs own input and tool serialization, usage fields and terminal events.
  `llm/transport.c` owns connection policy, bounded diagnostics and SSE delivery.
- `adapters/registry.c` matches media providers and explicit adapters. Each
  implementation under `adapters/<provider>/adapter_<provider>_*.c` owns its
  wire fields, capability defaults and interpretation of provider refusals.
  `media/references.c` applies configured limits and host bounds.
  `media/generation_controls.c` projects effective capabilities for clients.
  Presets are suggestions. Validate the effective request before uploading.
- Image and audio adapters return a response payload or output metadata.
  The video adapter submits once and queries one status at a time.
  `media/video_task.c` owns acceptance callbacks, polling deadlines, backoff,
  collection and reference cleanup. Only a valid running status renews idle
  time. A total deadline stays fixed. Resume skips submission.
- `media/output.c` streams into a private file in the destination directory.
  `media/validate.c` checks bounded image decoding and audio/video structure
  before exclusive publication. Provider-reported audio usage survives a
  download failure. Estimated image units require a validated image.

## Recovery

| Phase | Evidence and responsibility |
| --- | --- |
| Prepare | Validate options and references. A failed upload alone creates no generation restriction. |
| Submit | An explicit refusal can allow correction or a different model. An uncertain submission blocks duplicate generation. |
| Query | Keep the accepted task ID across cancellation, transient errors and denied access. The owner can resume after access is restored. |
| Download | A failed local save can follow billable work. Collect the accepted task or check the provider before generating again. |

The adapter supplies a bounded machine code and can map a known parameter
to a public tool field. The shared classifier handles HTTP defaults. Agent
owns recovery decisions and uses the existing runtime and ORM services for
persistence. Content review remains independent of model selection.
[Canvas](web-canvas.md) projects Chat decisions and retained results.

## Adding an adapter

Register the implementation, add the source to the manifest, and test
implicit selection, explicit override and unknown names. Check family
variants with and without dates, configuration overrides, the catalog and
the exact wire body. Exercise rejected arguments and corrected calls through
tool dispatch. Verify request counts, cancellation, cleanup and usage
against a local server. The [offline media test](../scripts/mock-server/README.md)
runs image, vision, video and Canvas workflows through a disposable FastCGI
service.
