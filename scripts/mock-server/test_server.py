"""Check the local provider's contracts, fault injection and independent tasks."""
import base64
import hashlib
import http.client
import json
from pathlib import Path
import tempfile
import threading
import time
import unittest

from server import MockServer, TASKS

IMAGE = '/v1/images/generations'
VISION = '/api/v3/chat/completions'
VIDEO = '/api/v3' + TASKS
POSTER = dict(model='fixture', prompt='Poster', size='160x96')
CLIP = dict(model='fixture', content=[dict(type='text', text='Zoom')], duration=1,
            resolution='480p')


def question(url):
    parts = [{'type': 'text', 'text': 'Check the poster against the brief.'},
             {'type': 'image_url', 'image_url': {'url': url, 'detail': 'auto'}}]
    return {'model': 'mock-vision', 'messages': [
        {'role': 'system', 'content': 'Inspect the image.'},
        {'role': 'user', 'content': parts},
    ]}


class ProviderTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.server = MockServer(0, Path(directory.name), image_delay=0, queue_delay=0, video_delay=0)
        self.addCleanup(self.server.server_close)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.addCleanup(self.server.shutdown)

    def call(self, path, body=None, status=200, mime='application/json', key='mock-only', method=None):
        client = http.client.HTTPConnection('127.0.0.1', self.server.server_port, timeout=8)
        try:
            if isinstance(body, dict):
                body = json.dumps(body).encode()
            client.request(method or ('GET' if body is None else 'POST'), path, body,
                           {'Content-Type': mime, 'Authorization': 'Bearer ' + key})
            response = client.getresponse()
            data = response.read()
            self.assertEqual(response.status, status, data[:250])
            if response.getheader('Content-Type') == 'application/json':
                return json.loads(data)
            return data
        finally:
            client.close()

    def test_image_and_multipart_edit(self):
        output = self.call(IMAGE, dict(POSTER, response_format='b64_json'))
        png = base64.b64decode(output['data'][0]['b64_json'], validate=True)
        self.assertTrue(png.startswith(b'\x89PNG'))
        body = b''
        for name, value in [('model', b'fixture'), ('prompt', b'edit'), ('size', b'160x96'),
                            ('image[]', png)]:
            body += f'--part\r\nContent-Disposition: form-data; name="{name}"\r\n\r\n'.encode()
            body += value + b'\r\n'
        output = self.call('/v1/images/edits', body + b'--part--\r\n',
                           mime='multipart/form-data; boundary=part')
        path = output['data'][0]['url'].removeprefix(self.server.base)
        self.assertTrue(self.call(path).startswith(b'\x89PNG'))

    def test_errors_and_no_forwarding(self):
        self.call(IMAGE, POSTER, 401, key='wrong')
        self.call('/v1/unknown', {}, 404)
        self.call(IMAGE, dict(POSTER, image='https://example.invalid/image.png'), 400)
        self.call('/assets/../trace.jsonl', status=404)
        for scenario, status in [('blocked', 400), ('rate-limit', 429), ('busy-once', 503)]:
            self.server.scenario = scenario
            self.server.attempts.clear()
            self.call(IMAGE, POSTER, status)
        image = self.call(IMAGE, POSTER)
        self.server.scenario = 'download-error'
        self.call(image['data'][0]['url'].removeprefix(self.server.base), status=404)

    def test_vision_json_and_stream(self):
        output = self.call(IMAGE, dict(POSTER, response_format='b64_json'))
        png = output['data'][0]['b64_json']
        body = question('data:image/png;base64,' + png)
        result = self.call('/v1/chat/completions', body)
        choice, = result['choices']
        self.assertEqual(choice['finish_reason'], 'stop')
        self.assertEqual(choice['message']['role'], 'assistant')
        answer = choice['message']['content']
        self.assertIn('Mock vision QA: PASS', answer)
        stream = self.call(VISION, dict(body, stream=True, stream_options={'include_usage': True}))
        events = stream.decode().strip().split('\n\n')
        self.assertEqual(events.pop(), 'data: [DONE]')
        chunks = [json.loads(event.removeprefix('data: ')) for event in events]
        self.assertTrue(all(chunk['object'] == 'chat.completion.chunk' for chunk in chunks))
        self.assertEqual(chunks[0]['choices'][0]['delta']['content'], answer)
        self.assertEqual(chunks[1]['choices'][0]['finish_reason'], 'stop')
        self.assertEqual(chunks[2]['usage']['total_tokens'], 0)
        trace = (self.server.root / 'trace.jsonl').read_text()
        self.assertNotIn(png, trace)
        self.assertNotIn('Check the poster', trace)
        sha = hashlib.sha256(base64.b64decode(png)).hexdigest()
        self.assertEqual(json.loads(trace.splitlines()[-1])['references'], [sha])

    def test_vision_rejects_text_only_remote_and_invalid_requests(self):
        self.call(VISION, {}, 401, key='wrong')
        for content in ('Hello', [{'type': 'text', 'text': 'Hello'}]):
            self.call(VISION, {'model': 'text', 'messages': [{'role': 'user', 'content': content}]}, 400)
        for url in ('https://example.invalid/image.png', 'file:///image.png',
                    'data:image/png;base64,!', 'data:image/png;base64,YWJj'):
            self.call(VISION, question(url), 400)
        self.assertFalse((self.server.root / 'trace.jsonl').exists())

    def test_video_failure_and_stall(self):
        for scenario, expected in [('failed', 'failed'), ('stuck', 'running')]:
            self.server.scenario = scenario
            task = self.call(VIDEO, CLIP)
            self.assertEqual(task['status'], 'queued')
            for _ in range(2):
                self.assertEqual(self.call(VIDEO + '/' + task['id'])['status'], expected)
        self.call(VIDEO + '/unknown', status=404)

    def test_video_upload_lifecycle(self):
        files = '/api/v3/files'
        mime = 'multipart/form-data; boundary=part'
        body = (b'--part\r\nContent-Disposition: form-data; name="purpose"\r\n\r\nagent\r\n'
                b'--part\r\nContent-Disposition: form-data; name="file"; filename="ref.mov"\r\n'
                b'Content-Type: video/quicktime\r\n\r\nfixture\r\n--part--\r\n')
        self.call(files, body, 401, mime, key='wrong')
        self.call(files, body.replace(b'video/quicktime', b'text/plain'), 400, mime)
        upload = self.call(files, body, 201, mime)
        self.assertEqual(upload['status'], 'processing')
        path = files + '/' + upload['id']
        self.call(path, status=401, key='wrong')
        self.call(path, status=401, key='wrong', method='DELETE')
        ready = self.call(path)
        self.assertEqual(ready['status'], 'active')

        def clip(url):
            ref = dict(type='video_url', role='reference_video', video_url={'url': url})
            return dict(CLIP, content=[*CLIP['content'], ref])

        self.call(VIDEO, clip('https://example.invalid/clip.mp4'), 400)
        self.assertEqual(self.call(VIDEO, clip(ready['download_url']))['status'], 'queued')
        self.assertTrue(self.call(path, method='DELETE')['deleted'])
        self.call(path, status=404)
        self.call(VIDEO, clip(ready['download_url']), 400)

    def test_concurrent_video_tasks(self):
        tasks = [self.call(VIDEO, CLIP)['id'] for _ in range(2)]
        urls = set()
        for token in reversed(tasks):
            deadline = time.monotonic() + 8
            while True:
                result = self.call(VIDEO + '/' + token)
                self.assertEqual(result['id'], token)
                if result['status'] == 'succeeded':
                    break
                self.assertEqual(result['status'], 'running')
                self.assertLess(time.monotonic(), deadline)
                time.sleep(.1)
            url = result['content']['video_url']
            urls.add(url)
            self.assertIn(b'ftyp', self.call(url.removeprefix(self.server.base))[:32])
        self.assertEqual(len(urls), 2)


if __name__ == '__main__':
    unittest.main()
