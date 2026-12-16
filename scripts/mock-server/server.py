#!/usr/bin/env python3
"""Local media API fixtures for Morph. No credentials, network upstream or paid fallback."""
import argparse
import base64
from concurrent.futures import Future, ThreadPoolExecutor
from dataclasses import dataclass
from email.parser import BytesParser
from email.policy import default
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import math
from pathlib import Path
import re
import secrets
import shutil
import signal
import subprocess
import tempfile
import threading
import time
from typing import Optional
from urllib.parse import urlsplit

TASKS = '/contents/generations/tasks'
VISION = '/chat/completions'
VISION_ANSWER = ('Mock vision QA: PASS. The image satisfies the requested visual criteria '
                 'for this test. No regeneration is needed.')
MAX_BODY = 32 * 1024 * 1024
SCENARIOS = ('success', 'blocked', 'rate-limit', 'busy-once', 'failed', 'stuck', 'download-error')


def digest(data):
    return hashlib.sha256(data).hexdigest()


def image_size(value):
    aliases = {'auto': 1024, '1k': 1024, '2k': 2048, '3k': 3072, '4k': 4096}
    value = str(value).lower()
    if value in aliases:
        return (aliases[value],) * 2
    match = re.fullmatch(r'(\d{1,4})x(\d{1,4})', value)
    if match:
        w, h = map(int, match.groups())
        if 16 <= min(w, h) and max(w, h) <= 8192 and w * h <= 4096 ** 2:
            return w, h
    raise ValueError('Invalid image size')


def video_size(body):
    ratio = body.get('ratio', '16:9')
    if ratio in ('adaptive', 'auto'):
        ratio = '16:9'
    if ratio not in ('16:9', '9:16', '1:1', '4:3', '3:4', '21:9', '3:2', '2:3'):
        raise ValueError('Invalid ratio')
    x, y = map(int, ratio.split(':'))
    short = {'480p': 480, '720p': 720, '1080p': 1080, '4k': 2160}.get(
        str(body.get('resolution', '720p')).lower())
    if not short:
        raise ValueError('Invalid resolution')
    scale = min(short / min(x, y), 3840 / max(x, y))
    return round(x * scale / 2) * 2, round(y * scale / 2) * 2


def reference(value):
    if isinstance(value, bytes):
        return value
    if not isinstance(value, str) or not re.match(r'^data:image/(png|jpeg|webp);base64,', value):
        raise ValueError('Use an inline PNG, JPEG or WebP image. Remote URLs are disabled.')
    return base64.b64decode(value.split(',', 1)[1], validate=True)


def image_codec(source):
    if source.startswith(b'\x89PNG\r\n\x1a\n'):
        return 'png'
    if source.startswith(b'\xff\xd8\xff'):
        return 'mjpeg'
    if source.startswith(b'RIFF') and source[8:12] == b'WEBP':
        return 'webp'
    raise ValueError('Malformed image')


def vision_input(body):
    """Accept Morph's img_qa request without acting as a text model."""
    messages = body.get('messages')
    if (not isinstance(messages, list) or not messages or messages[-1].get('role') != 'user'
            or any(msg.get('role') != 'system' for msg in messages[:-1])):
        raise ValueError('Expected an image question in a user message')
    parts = messages[-1].get('content')
    if not isinstance(parts, list) or body.get('tools'):
        raise ValueError('Only vision requests with text and inline images are supported')
    if (not isinstance(body.get('stream', False), bool)
            or not isinstance(body.get('stream_options', {}), dict)):
        raise TypeError('Expected a boolean stream and a stream_options object')
    text, images = [], []
    for part in parts:
        if part.get('type') == 'text':
            text.append(part['text'])
        elif part.get('type') == 'image_url':
            image = reference(part['image_url']['url'])
            image_codec(image)
            images.append(image)
        else:
            raise ValueError('Unsupported vision content part')
    if not images:
        raise ValueError('Missing inline image')
    return ' '.join(text), images


def render(path, size, seed, source=None, duration=None):
    """Render a deterministic test card or animate an inline reference."""
    w, h = size
    cmd = ['ffmpeg', '-nostdin', '-loglevel', 'error', '-filter_threads', '1', '-threads', '1']
    if source is not None:
        codec = image_codec(source)
        cmd += ['-protocol_whitelist', 'pipe', '-f', 'image2pipe', '-c:v', codec, '-i', 'pipe:0']
    else:
        cmd += ['-f', 'lavfi', '-i', f'gradients=s={w}x{h}:n=3:c0=0x{seed[:6]}:c1=0x{seed[6:12]}'
                f':c2=0x{seed[12:18]}:x0=0:y0=0:x1={w}:y1={h}:seed=1']
    filters = [f'scale={w}:{h}:force_original_aspect_ratio=increase', f'crop={w}:{h}', 'setsar=1']
    if not source or not duration:
        filters += ['drawgrid=w=96:h=96:t=1:c=white@0.25',
                    'drawbox=x=iw*.05:y=ih*.05:w=iw*.9:h=ih*.9:t=3:c=white@0.8']
    if duration:
        frames = duration * 12
        filters += [f"zoompan=z='1+0.12*on/{frames}':x='iw/2-iw/zoom/2':"
                    f"y='ih/2-ih/zoom/2':d={frames}:s={w}x{h}:fps=12"]
        cmd += ['-frames:v', str(frames), '-c:v', 'libx264', '-preset', 'ultrafast',
                '-pix_fmt', 'yuv420p', '-movflags', '+faststart']
    else:
        cmd += ['-frames:v', '1', '-c:v', 'png', '-pix_fmt', 'rgb24']
    cmd += ['-vf', ','.join(filters), '-threads', '2', str(path)]
    subprocess.run(cmd, input=source or b'', stderr=subprocess.PIPE, check=True, timeout=60)


@dataclass
class Task:
    started: float
    future: Optional[Future]
    name: str


class MockServer(ThreadingHTTPServer):
    daemon_threads = False
    request_queue_size = 64

    def __init__(self, port, root, scenario='success', image_delay=1, queue_delay=2, video_delay=6):
        self.workers = ThreadPoolExecutor(max_workers=2)
        super().__init__(('127.0.0.1', port), Handler)
        self.base = f'http://127.0.0.1:{self.server_port}'
        self.root = root
        self.scenario = scenario
        self.image_delay = image_delay
        self.queue_delay = queue_delay
        self.video_delay = video_delay
        self.lock = threading.Lock()
        self.tasks = {}
        self.assets = set()
        self.uploads = {}
        self.attempts = set()

    def server_close(self):
        super().server_close()
        self.workers.shutdown(wait=True)

    def trace(self, event, **fields):
        entry = dict(event=event, time=time.time(), **fields)
        with self.lock:
            with (self.root / 'trace.jsonl').open('a', encoding='utf8') as out:
                print(json.dumps(entry), file=out)
        print(json.dumps(entry), flush=True)


class Handler(BaseHTTPRequestHandler):
    timeout = 15

    def log_message(self, *args):
        pass

    def reply(self, data, status=200, mime='application/json'):
        raw = json.dumps(data).encode() if mime == 'application/json' else data
        self.send_response(status)
        self.send_header('Content-Type', mime)
        self.send_header('Content-Length', str(len(raw)))
        self.end_headers()
        self.wfile.write(raw)

    def error(self, status, code, message):
        self.reply({'error': {'code': code, 'message': message}}, status)

    def route(self):
        return re.sub('^/(?:api/v3|v1)/', '/', urlsplit(self.path).path)

    def authorized(self):
        if self.headers.get('Authorization') == 'Bearer mock-only':
            return True
        self.error(401, 'Unauthorized', 'Use the local mock-only key')
        return False

    def body(self):
        size = int(self.headers.get('Content-Length', '0'))
        if not 0 < size <= MAX_BODY:
            raise ValueError('Expected a request body of at most 32 MiB')
        data = self.rfile.read(size)
        if len(data) != size:
            raise ValueError('Incomplete body')
        content_type = self.headers.get('Content-Type', '')
        if content_type.startswith('multipart/form-data'):
            msg = BytesParser(policy=default).parsebytes(
                f'Content-Type: {content_type}\r\n\r\n'.encode() + data)
            fields = {}
            for part in msg.iter_parts():
                key = part.get_param('name', header='content-disposition')
                raw = part.get_payload(decode=True)
                if key in ('image', 'image[]'):
                    fields.setdefault('image', []).append(raw)
                elif key == 'file':
                    if 'file' in fields or part.get_content_type() not in ('video/mp4', 'video/quicktime'):
                        raise ValueError('Expected one MP4 or MOV reference')
                    fields[key] = raw
                elif key in ('model', 'prompt', 'size', 'response_format', 'purpose'):
                    fields[key] = raw.decode()
            return fields
        fields = json.loads(data)
        if not isinstance(fields, dict):
            raise ValueError('Expected a JSON object')
        return fields

    def do_POST(self):
        try:
            self.generate()
        except (TypeError, KeyError, ValueError, AttributeError) as exc:
            self.error(400, 'InvalidParameter', str(exc)[:100])
        except (subprocess.SubprocessError, OSError):
            self.error(500, 'RenderFailed', 'Check the image input and local FFmpeg installation')

    def upload_video(self, body):
        raw = body.get('file')
        if body.get('purpose') != 'agent' or not isinstance(raw, bytes) or not raw:
            raise ValueError('Expected a multipart agent video upload')
        token = secrets.token_hex(12)
        sha = digest(raw)
        # Morph passes the resulting URL back as a reference. Keep only the digest.
        with self.server.lock:
            self.server.uploads[token] = sha
        self.server.trace('upload', id=token, sha256=sha)
        self.reply({'id': token, 'status': 'processing'}, 201)

    def file_metadata(self, route, delete=False):
        if not self.authorized():
            return
        token = route.removeprefix('/files/')
        with self.server.lock:
            uploads = self.server.uploads
            sha = uploads.pop(token, None) if delete else uploads.get(token)
        if not sha:
            return self.error(404, 'FileNotFound', 'Unknown local upload')
        if delete:
            self.server.trace('delete', id=token)
            return self.reply({'id': token, 'deleted': True})
        self.reply({'id': token, 'status': 'active',
                    'download_url': self.server.base + '/references/' + token})

    def video_reference(self, url):
        prefix = self.server.base + '/references/'
        if not isinstance(url, str) or not url.startswith(prefix):
            raise ValueError('Use a video uploaded to this mock. Remote URLs are disabled.')
        with self.server.lock:
            sha = self.server.uploads.get(url[len(prefix):])
        if not sha:
            raise ValueError('Unknown or deleted video reference')
        return sha

    def vision_reply(self, body, token):
        meta = {'id': 'chatcmpl-' + token, 'created': int(time.time()), 'model': body['model']}
        message = {'role': 'assistant', 'content': VISION_ANSWER}
        usage = {'prompt_tokens': 0, 'completion_tokens': 0, 'total_tokens': 0}
        if not body.get('stream'):
            choice = {'index': 0, 'message': message, 'finish_reason': 'stop'}
            return self.reply({**meta, 'object': 'chat.completion', 'choices': [choice], 'usage': usage})

        meta['object'] = 'chat.completion.chunk'
        chunks = [
            {**meta, 'choices': [{'index': 0, 'delta': message, 'finish_reason': None}]},
            {**meta, 'choices': [{'index': 0, 'delta': {}, 'finish_reason': 'stop'}]},
        ]
        if body.get('stream_options', {}).get('include_usage'):
            chunks.append({**meta, 'choices': [], 'usage': usage})
        events = ''.join('data: ' + json.dumps(chunk) + '\n\n' for chunk in chunks)
        self.reply((events + 'data: [DONE]\n\n').encode(), mime='text/event-stream')

    def generate(self):
        server = self.server
        route = self.route()
        if route not in ('/images/generations', '/images/edits', TASKS, '/files', VISION):
            return self.error(404, 'UnknownEndpoint', 'No upstream configured')
        if not self.authorized():
            return
        body = self.body()
        if route == '/files':
            return self.upload_video(body)
        if not isinstance(body.get('model'), str) or not 0 < len(body['model']) <= 200:
            raise ValueError('Missing model')
        videos = []
        if route == VISION:
            prompt, refs = vision_input(body)
        elif route == TASKS:
            parts = body['content']
            prompt = ' '.join(x['text'] for x in parts if x['type'] == 'text')
            refs = [reference(x['image_url']['url']) for x in parts if x['type'] == 'image_url']
            videos = [self.video_reference(x['video_url']['url'])
                      for x in parts if x['type'] == 'video_url']
            if any(x['type'] not in ('text', 'image_url', 'video_url') for x in parts):
                raise ValueError('Only image and uploaded video references are supported')
        else:
            prompt = body['prompt']
            inputs = body.get('image', [])
            refs = [reference(x) for x in (inputs if isinstance(inputs, list) else [inputs])]
            if route == '/images/edits' and not refs:
                raise ValueError('Missing edit reference')
        if body.get('n', 1) != 1:
            raise ValueError('Only one output is supported per request')
        if not isinstance(prompt, str) or not prompt.strip():
            raise ValueError('Missing prompt')
        seed = digest(prompt.encode())
        token = secrets.token_hex(12)
        server.trace('submit', id=token, route=route, model=body['model'],
                     prompt_sha256=seed, references=[digest(x) for x in refs],
                     video_references=videos)
        with server.lock:
            first = route not in server.attempts
            server.attempts.add(route)
        if server.scenario == 'blocked':
            return self.error(400, 'OutputImageSensitiveContentDetected.PolicyViolation',
                              'Mock content policy rejection')
        if server.scenario == 'rate-limit':
            return self.error(429, 'RateLimitExceeded', 'Mock rate limit')
        if server.scenario == 'busy-once' and first:
            return self.error(503, 'ServiceUnavailable', 'Retry the mock request')
        if route == VISION:
            return self.vision_reply(body, token)
        source = refs[0] if refs else None
        if route == TASKS:
            duration = body.get('duration', 5)
            if type(duration) is not int or not 1 <= duration <= 30:
                raise ValueError('Invalid video duration')
            name = token + '.mp4'
            size = video_size(body)
            if videos:
                seed = digest((seed + ''.join(videos)).encode())
            future = None
            if server.scenario not in ('failed', 'stuck'):
                future = server.workers.submit(render, server.root / name, size, seed, source, duration)
            with server.lock:
                server.tasks[token] = Task(time.monotonic(), future, name)
            return self.reply({'id': token, 'status': 'queued'})

        name = token + '.png'
        path = server.root / name
        time.sleep(server.image_delay)
        server.workers.submit(render, path, image_size(body.get('size', '2K')), seed, source).result()
        raw = path.read_bytes()
        with server.lock:
            server.assets.add(name)
        server.trace('image', id=token, sha256=digest(raw))
        if body.get('response_format') == 'b64_json':
            item = {'b64_json': base64.b64encode(raw).decode()}
        else:
            item = {'url': server.base + '/assets/' + name}
        self.reply({'created': int(time.time()), 'data': [item]})

    def poll(self, token):
        server = self.server
        with server.lock:
            task = server.tasks.get(token)
        if not task:
            return self.error(404, 'TaskNotFound', 'Unknown local task')
        age = time.monotonic() - task.started
        result = {'id': token, 'status': 'queued'}
        if age >= server.queue_delay:
            result['status'] = 'running'
            if age >= server.queue_delay + server.video_delay and server.scenario != 'stuck':
                if task.future and not task.future.done():
                    server.trace('poll', id=token, status='running')
                    return self.reply(result)
                if not task.future or task.future.exception():
                    result.update(status='failed', error={'code': 'MockFailure',
                                                          'message': 'Video generation failed'})
                else:
                    with server.lock:
                        server.assets.add(task.name)
                    result.update(status='succeeded',
                                  content={'video_url': server.base + '/assets/' + task.name})
        server.trace('poll', id=token, status=result['status'])
        self.reply(result)

    def do_DELETE(self):
        route = self.route()
        if route.startswith('/files/'):
            return self.file_metadata(route, delete=True)
        self.error(404, 'UnknownEndpoint', 'No upstream configured')

    def do_GET(self):
        server = self.server
        route = self.route()
        if route == '/health':
            return self.reply({'service': 'morph-mock', 'scenario': server.scenario})
        if route.startswith('/files/'):
            return self.file_metadata(route)
        if route.startswith(TASKS + '/'):
            if not self.authorized():
                return
            return self.poll(route[len(TASKS) + 1:])
        if route.startswith('/assets/'):
            name = route[len('/assets/'):]
            with server.lock:
                ready = name in server.assets
            if ready and server.scenario != 'download-error':
                mime = 'video/mp4' if name.endswith('.mp4') else 'image/png'
                return self.reply((server.root / name).read_bytes(), mime=mime)
        self.error(404, 'NotFound', 'Unknown or unavailable mock asset')


def seconds(value):
    delay = float(value)
    if not math.isfinite(delay) or not 0 <= delay <= 600:
        raise argparse.ArgumentTypeError('Expected 0–600 seconds')
    return delay


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--port', type=int, default=9900)
    parser.add_argument('--scenario', choices=SCENARIOS, default='success')
    parser.add_argument('--image-delay', type=seconds, default=1)
    parser.add_argument('--queue-delay', type=seconds, default=2)
    parser.add_argument('--video-delay', type=seconds, default=6)
    args = parser.parse_args()
    if not shutil.which('ffmpeg'):
        parser.error('ffmpeg with libx264 is required')
    signal.signal(signal.SIGTERM, signal.default_int_handler)
    with tempfile.TemporaryDirectory(prefix='morph-media-') as directory:
        with MockServer(root=Path(directory), **vars(args)) as server:
            print(f'Morph mock listening at {server.base} ({args.scenario})', flush=True)
            try:
                server.serve_forever()
            except KeyboardInterrupt:
                pass


if __name__ == '__main__':
    main()
