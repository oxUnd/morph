#!/bin/sh
# JSON-RPC demo with explicit params and optional context.settings.
exec python3 -c '
import json
import sys


def reply(identifier, **payload):
    print(json.dumps(dict(jsonrpc="2.0", id=identifier, **payload), ensure_ascii=False))


try:
    request = json.loads(sys.stdin.readline())
    if not isinstance(request, dict):
        raise ValueError("request must be an object")
except (ValueError, TypeError):
    reply(None, error=dict(code=-32700, message="invalid JSON-RPC request"))
    sys.exit(0)

identifier = request.get("id", 1)
params = request.get("params", {})
context = request.get("context", {})
settings = context.get("settings", {}) if isinstance(context, dict) else {}
if not isinstance(params, dict) or not isinstance(settings, dict):
    reply(identifier, error=dict(code=-32602, message="params and settings must be objects"))
    sys.exit(0)

text = params.get("text")
target = params.get("target_lang", params.get("target_language", settings.get("target_lang")))
if not isinstance(text, str) or not text:
    reply(identifier, error=dict(code=-32602, message="missing text param"))
    sys.exit(0)

if not isinstance(target, str) or not target:
    reply(identifier, error=dict(code=-32602, message="missing target_lang or target_language param"))
    sys.exit(0)

if target in ("zh", "chinese", "Chinese", "中文"):
    translated = "你好，世界" if text.lower() == "hello world" else "【翻译结果】 " + text
elif target in ("en", "english", "英文"):
    translated = "[Translated] " + text
elif target in ("ja", "japanese", "日文"):
    translated = "【翻訳結果】 " + text
else:
    translated = text + " (translated to " + target + ")"

reply(identifier, result=dict(translated=translated))
'
