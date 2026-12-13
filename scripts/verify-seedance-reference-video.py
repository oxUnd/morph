#!/usr/bin/env python3
"""Live probe: upload a synthetic clip through Ark Files, then reference its URL."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import time
import tomllib
import urllib.error
import urllib.parse
import urllib.request
import uuid


class Probe:
    def __init__(self, arguments):
        self.arguments = arguments
        self.directory = arguments.output.resolve()
        self.directory.mkdir(parents=True, exist_ok=True)
        private = json.loads(arguments.environment_file.read_text()) if arguments.environment_file else {}
        config = tomllib.loads(arguments.config.read_text())
        self.entry = dict(config['model']['video'])
        if arguments.model_key:
            override = self.entry.get(arguments.model_key)
            if arguments.model_key not in self.entry.get('models', []) or not isinstance(override, dict):
                raise ValueError('The video model key is not configured')
            if 'provider' in override and override['provider'] != self.entry.get('provider'):
                for field in ('api_base', 'api_key', 'api_key_env', 'adapter', 'extra_body_json'):
                    self.entry.pop(field, None)
            if 'api_key_env' in override:
                self.entry.pop('api_key', None)
            if 'api_key' in override:
                self.entry.pop('api_key_env', None)
            self.entry.update(override)
        if self.entry.get('adapter') not in (None, '', 'volcengine-videos') or (
                not self.entry.get('adapter') and self.entry.get('provider') != 'volcengine'):
            raise ValueError('This probe requires the Volcengine video adapter')
        self.base = self.entry['api_base'].rstrip('/')
        self.key = self.entry.get('api_key') or os.environ.get(self.entry.get('api_key_env', '')) or private.get(self.entry.get('api_key_env', ''))
        if not self.key:
            raise ValueError('The configured video API credential is unavailable')
        proxies = {scheme: private[scheme + '_proxy'] for scheme in ('http', 'https') if private.get(scheme + '_proxy')}
        self.opener = urllib.request.build_opener(urllib.request.ProxyHandler(proxies)) if proxies else urllib.request.build_opener()
        self.report = {'model': self.entry['model'], 'model_key': arguments.model_key, 'attempts': []}
        self.files = []
        self.in_use = set()
        self.secrets = [self.key]

    def redact(self, text):
        text = str(text)
        for secret in self.secrets:
            text = text.replace(secret, '[redacted]')
        return re.sub(r'https?://[^\s"<>]+', '[redacted URL]', text)[:1000]

    def save(self):
        (self.directory / 'report.json').write_text(json.dumps(self.report, indent=2) + '\n')

    def request(self, method, url, body=None, content_type=None, authenticated=True):
        headers = {'Authorization': 'Bearer ' + self.key} if authenticated else {}
        if content_type:
            headers['Content-Type'] = content_type
        request = urllib.request.Request(url, data=body, method=method, headers=headers)
        try:
            with self.opener.open(request, timeout=45) as response:
                return response.status, response.read()
        except urllib.error.HTTPError as error:
            return error.code, error.read(8192)

    def api(self, method, path, payload=None):
        status, body = self.request(method, self.base + path,
                                    json.dumps(payload).encode() if payload is not None else None,
                                    'application/json' if payload is not None else None)
        try:
            data = json.loads(body) if body else {}
        except ValueError:
            data = {'error': {'message': self.redact(body.decode(errors='replace'))}}
        return status, data

    def make_clip(self, seconds):
        path = self.directory / f'reference-{seconds}s.mp4'
        subprocess.run(['ffmpeg', '-hide_banner', '-loglevel', 'error', '-y',
                        '-f', 'lavfi', '-i',
                        'color=c=0x20354a:s=640x640:r=24,drawbox=x=80:y=240:w=100:h=100:color=red:t=fill',
                        '-t', str(seconds), '-c:v', 'libx264', '-pix_fmt', 'yuv420p',
                        '-movflags', '+faststart', str(path)], check=True)
        return path

    def error(self, status, data):
        error = data.get('error') or {}
        return {'http_status': status, 'code': str(error.get('code', '')),
                'message': self.redact(error.get('message', data))}

    def attempt(self, seconds):
        result = {'reference_seconds': seconds}
        self.report['attempts'].append(result)
        path = self.make_clip(seconds)
        boundary = 'morph-' + uuid.uuid4().hex
        prefix = (f'--{boundary}\r\nContent-Disposition: form-data; name="purpose"\r\n\r\nagent\r\n'
                  f'--{boundary}\r\nContent-Disposition: form-data; name="expire_at"\r\n\r\n{int(time.time()) + 86460}\r\n'
                  f'--{boundary}\r\nContent-Disposition: form-data; name="file"; filename="{path.name}"\r\n'
                  'Content-Type: video/mp4\r\n\r\n').encode()
        status, raw = self.request('POST', self.base + '/files',
                                   prefix + path.read_bytes() + f'\r\n--{boundary}--\r\n'.encode(),
                                   'multipart/form-data; boundary=' + boundary)
        data = json.loads(raw)
        if status not in (200, 201):
            result['upload_error'] = self.error(status, data)
            self.save()
            print(json.dumps(result), flush=True)
            return False
        file_id = data.get('id')
        if not file_id:
            raise ValueError('Files upload returned no ID')
        self.files.append(file_id)
        result['file_id'] = file_id
        deadline = time.monotonic() + 90
        while not (data.get('status') == 'active' and data.get('download_url')):
            if data.get('status') in ('failed', 'deleted') or time.monotonic() >= deadline:
                result['file_error'] = self.error(status, data)
                self.save()
                return False
            time.sleep(1)
            status, data = self.api('GET', '/files/' + urllib.parse.quote(file_id, safe=''))
            if status != 200:
                result['file_error'] = self.error(status, data)
                self.save()
                return False
        url = data['download_url']
        self.secrets.append(url)
        status, original = self.request('GET', url, authenticated=False)
        result['anonymous_download_status'] = status
        result['original_bytes_preserved'] = hashlib.sha256(original).digest() == hashlib.sha256(path.read_bytes()).digest()
        if status != 200 or not result['original_bytes_preserved']:
            self.save()
            return False
        payload = {'model': self.entry['model'], 'content': [
            {'type': 'text', 'text': 'Use video 1 as the visual reference. A red square on a dark blue background moves slowly to the right. Keep the same simple geometric style. No people or text.'},
            {'type': 'video_url', 'video_url': {'url': url}, 'role': 'reference_video'}],
            'duration': 4, 'resolution': '480p', 'ratio': '1:1',
            'generate_audio': False, 'watermark': True}
        self.in_use.add(file_id)
        status, data = self.api('POST', '/contents/generations/tasks', payload)
        if status not in (200, 201):
            if 400 <= status < 500:
                self.in_use.discard(file_id)
            result['generation_error'] = self.error(status, data)
            self.save()
            print(json.dumps(result), flush=True)
            return False
        task_id = data.get('id')
        if not task_id:
            raise ValueError('Generation returned no task ID')
        result['task_id'] = task_id
        self.save()
        print(json.dumps({'reference_seconds': seconds, 'stage': 'submitted', 'task_id': task_id}), flush=True)
        deadline = time.monotonic() + self.arguments.timeout
        previous_state = None
        while time.monotonic() < deadline:
            status, data = self.api('GET', '/contents/generations/tasks/' + urllib.parse.quote(task_id, safe=''))
            state = data.get('status', '')
            result['generation_status'] = state
            if state != previous_state:
                print(json.dumps({'task_id': task_id, 'status': state}), flush=True)
                self.save()
                previous_state = state
            if status != 200 or state in ('failed', 'expired', 'cancelled'):
                if state in ('failed', 'expired', 'cancelled'):
                    self.in_use.discard(file_id)
                result['generation_error'] = self.error(status, data)
                self.save()
                print(json.dumps(result), flush=True)
                return False
            if state == 'succeeded':
                self.in_use.discard(file_id)
                result['usage'] = data.get('usage', {})
                output = data.get('content', {}).get('video_url')
                if not output:
                    raise ValueError('Successful task returned no output URL')
                status, video = self.request('GET', output, authenticated=False)
                result['output_download_status'] = status
                if status == 200:
                    destination = self.directory / f'generated-from-{seconds}s.mp4'
                    destination.write_bytes(video)
                    result['output_file'] = str(destination)
                    self.report['verified'] = True
                self.save()
                print(json.dumps(result), flush=True)
                return status == 200
            time.sleep(3)
        result['generation_error'] = {'message': 'Probe deadline exceeded; task may still finish remotely'}
        self.save()
        return False

    def cleanup(self):
        self.report['cleanup'] = []
        for file_id in self.files:
            if file_id in self.in_use:
                self.report['cleanup'].append({'file_id': file_id, 'retained_until_expiry': True})
                continue
            status, data = self.api('DELETE', '/files/' + urllib.parse.quote(file_id, safe=''))
            self.report['cleanup'].append({'file_id': file_id, 'http_status': status})
        self.save()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--config', type=Path, default=Path.home() / '.morph/config.toml')
    parser.add_argument('--environment-file', type=Path)
    parser.add_argument('--model-key', default='')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--reference-seconds', type=int, default=1)
    parser.add_argument('--try-valid-duration', action='store_true', help='After a duration rejection, also probe a 2-second reference')
    parser.add_argument('--timeout', type=int, default=600)
    arguments = parser.parse_args()
    probe = Probe(arguments)
    success = False
    try:
        success = probe.attempt(arguments.reference_seconds)
        error = probe.report['attempts'][-1].get('generation_error', {})
        if not success and arguments.try_valid_duration and arguments.reference_seconds == 1 and re.search('duration|length|second|时长', error.get('message', ''), re.I):
            print('One-second reference rejected for duration; testing the documented two-second minimum.', flush=True)
            success = probe.attempt(2)
    finally:
        probe.cleanup()
    return 0 if success else 1


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (ValueError, OSError, urllib.error.URLError) as error:
        print('Probe failed: ' + re.sub(r'https?://\S+', '[redacted URL]', str(error)), file=sys.stderr)
        sys.exit(1)
