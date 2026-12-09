# demo-translate

An `exec` ext that translates text between languages (hardcoded demo responses).

## Type

`exec` — runs as a subprocess communicating over stdin/stdout via JSON-RPC 2.0.
The shell launcher requires Python 3 for JSON parsing and escaping. The manifest
enables `exec_context` so settings arrive separately from tool arguments.

## Install

Copy to `~/.morph/exts/`:

```bash
cp -r exts/demo-translate ~/.morph/exts/
chmod +x ~/.morph/exts/demo-translate/translate.sh
```

## Usage

The ReAct loop calls it automatically:

```
> translate hello world to Chinese
[Action] translate({"text":"hello world","target_lang":"zh"})
[Obs]   {"translated":"你好，世界"}
```

## Manual test

```bash
echo '{"jsonrpc":"2.0","id":1,"method":"run","params":{"text":"hello world","target_lang":"zh"}}' | \
  ~/.morph/exts/demo-translate/translate.sh
```

Output:

```json
{"jsonrpc":"2.0","id":1,"result":{"translated":"你好，世界"}}
```

## Permission

`sandbox_capabilities = ["exec"]` permits the shell launcher to run Python 3.

## Default language

```toml
[ext.plugins.translate.config]
target_lang = "zh"
```

Restart Morph after changes. An explicit tool `target_lang` or `target_language`
argument takes precedence. The demo reads the default from `context.settings`;
it does not mistake settings for tool arguments.

## Supported languages

Hardcoded demo: `zh`/`en`/`ja`. Unknown languages return a fallback response.
