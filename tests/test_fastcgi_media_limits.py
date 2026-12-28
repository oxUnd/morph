"""Exercise media recovery through the real Chat model request loop."""
from collections import Counter
import io
import json
from pathlib import Path
import queue
import threading
import wave

import test_fastcgi_ask_user as harness


class MediaModel(harness.Model):
    def do_POST(self):
        if self.path.endswith('/images/generations') and hasattr(self.server, 'image_calls'):
            data = json.loads(self.rfile.read(int(self.headers['Content-Length'])))
            self.server.image_calls.put((data['model'], data['prompt'], data['size']))
            self.send_response(200)
            self.send_header('Content-Type', 'application/json')
            self.end_headers()
            png = ('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42m'
                   'Nk+A8AAQUBAScY42YAAAAASUVORK5CYII=')
            self.wfile.write(json.dumps({'data': [{'b64_json': png}]}).encode())
            return
        if not self.path.endswith('/contents/generations'):
            return super().do_POST()
        data = json.loads(self.rfile.read(int(self.headers['Content-Length'])))
        prompt = data['content'][0]['text']
        with self.server.audio_lock:
            self.server.audio_calls[prompt] += 1
            refused = prompt in self.server.refused
        if refused:
            response = {'error': {'code': 'ModelAccountConcurrentRequestsLimitExceeded',
                                  'message': 'private provider diagnostic'}}
            self.send_response(429)
        else:
            url = f'http://127.0.0.1:{self.server.server_port}/sample.wav'
            response = {'id': prompt, 'content': {'audios': [{'url': url}]},
                        'output_format': 'wav', 'usage': {'duration_ms': 100}}
            self.send_response(200)
        self.send_header('Content-Type', 'application/json')
        self.end_headers()
        self.wfile.write(json.dumps(response).encode())

    def do_GET(self):
        assert self.path == '/sample.wav'
        data = io.BytesIO()
        with wave.open(data, 'wb') as audio:
            audio.setparams((1, 2, 16000, 0, 'NONE', 'uncompressed'))
            audio.writeframes(bytes(3200))
        self.send_response(200)
        self.send_header('Content-Type', 'audio/wav')
        self.end_headers()
        self.wfile.write(data.getvalue())


def verify_image_corrections(call, endpoint, user, model):
    session = harness.request(endpoint, '/api/sessions', {'name': 'Image corrections'}, user)['id']
    route = f'/api/sessions/{session}'
    stream = harness.EventStream(endpoint, session, user)
    model.image_calls = queue.Queue()
    try:
        turn = harness.request(endpoint, route + '/turns',
                               {'prompt': 'Illustrate two pages.'}, user)['turn_id']
        body, release = MediaModel.requests.get(timeout=8)
        tool = next(t['function'] for t in body['tools'] if t['function']['name'] == 'img_gen')
        spec = tool['parameters']['properties']['size']
        assert spec['default'] == '2k' and spec['minLength'] == 1, spec
        for text in (tool['description'], spec['description']):
            assert '3686400' in text and '16777216' in text and '2816x1584' in text, text
        prompts = ['Tadpoles', 'Frog']
        files = set()
        for size in ('1920x1200', '2816x1584'):
            release.delta = {'tool_calls': [
                {'index': i, 'id': f'page-{i}-{size}', 'type': 'function',
                 'function': {'name': 'img_gen', 'arguments': json.dumps(
                     dict(prompt=prompt, model_key='seedream_flash', size=size))}}
                for i, prompt in enumerate(prompts)]}
            release.set()
            body, release = MediaModel.requests.get(timeout=10)
            results = {m['tool_call_id']: m['content'] for m in body['messages']
                       if m.get('role') == 'tool'}
            for i in range(len(prompts)):
                text = results[f'page-{i}-{size}']
                if size == '1920x1200':
                    assert model.image_calls.empty()
                    hints = ('img_gen', 'size', size, '2816x1584', 'No image request')
                    assert all(word in text for word in hints), text
                else:
                    payload = json.loads(text)
                    assert payload['ok'] and len(payload['artifacts']) == 1, payload
                    path = Path(payload['artifacts'][0]['path'])
                    assert path.is_file() and path.read_bytes().startswith(b'\x89PNG'), path
                    files.add(path)
        assert len(files) == len(prompts), files
        assert sorted(model.image_calls.get_nowait() for _ in prompts) == sorted(
            ('doubao-seedream-5-0-flash-260915', prompt, '2816x1584') for prompt in prompts)
        release.delta = {'content': 'Both illustrations are ready.'}
        release.set()
        _, end = stream.wait('turn_end', turn=turn)
        assert end['status'] == 'completed' and end['execution_rc'] == 0, end
        assert model.image_calls.empty()
        print('PASS: two local size rejections allow exactly two corrected image submissions')
    finally:
        stream.close()
        del model.image_calls
    assert call(endpoint, 'DELETE', route, user=user)[0] == 204


def verify_audio_limits(call, endpoint, user, model):
    prompts = [f'voice-{index}' for index in range(9)]
    rejected = prompts[1::2]
    model.audio_lock = threading.Lock()
    model.audio_calls = Counter()
    model.refused = set(rejected)
    session = harness.request(endpoint, '/api/sessions', {'name': 'Audio recovery'}, user)['id']
    stream = harness.EventStream(endpoint, session, user)
    route = f'/api/sessions/{session}'
    try:
        turn = harness.request(endpoint, route + '/turns',
                               {'prompt': 'Generate nine audio clips.'}, user)['turn_id']
        _, release = MediaModel.requests.get(timeout=8)
        files = {}
        for batch, lines in enumerate((prompts, rejected[:2], rejected[2:])):
            ids = [f'batch-{batch}-{line}' for line in lines]
            release.delta = {'tool_calls': [
                {'index': i, 'id': ids[i], 'type': 'function',
                 'function': {'name': 'audio_gen', 'arguments': json.dumps({'prompt': line})}}
                for i, line in enumerate(lines)]}
            release.set()
            body, release = MediaModel.requests.get(timeout=10)
            results = {msg['tool_call_id']: msg['content'] for msg in body['messages']
                       if msg.get('role') == 'tool'}
            for line, call_id in zip(lines, ids):
                content = results[call_id]
                if not batch and line in rejected:
                    assert 'ModelAccountConcurrentRequestsLimitExceeded' in content, content
                    assert 'Reduce concurrency for this model' in content, content
                    assert 'only refused' in content, content
                    assert 'private provider diagnostic' not in content
                else:
                    path = json.loads(content)['data']['path']
                    assert Path(path).is_file() and line not in files
                    files[line] = path
            if not batch:
                with model.audio_lock:
                    assert model.audio_calls == Counter(prompts), model.audio_calls
                    model.refused.clear()
            assert all(path in json.dumps(results) for path in files.values())
        release.delta = {'content': 'All nine audio clips are ready.'}
        release.set()
        _, end = stream.wait('turn_end', turn=turn)
        assert end['status'] == 'completed' and end['execution_rc'] == 0, end
        assert len(set(files.values())) == 9
        assert model.audio_calls == Counter(prompts + rejected), model.audio_calls
        print('PASS: partial audio batch reaches Chat and only refused calls are retried')

        # All calls refused. The model must still be able to report a blocker,
        # even when the last two retries use exactly the same arguments.
        with model.audio_lock:
            model.refused.add('unavailable')
        turn = harness.request(endpoint, route + '/turns',
                               {'prompt': 'Generate one more clip.'}, user)['turn_id']
        body, release = MediaModel.requests.get(timeout=8)
        assert all(path in json.dumps(body['messages']) for path in files.values())
        for attempt in range(3):
            call_id = f'limited-{attempt}'
            release.delta = {'tool_calls': [{
                'index': 0, 'id': call_id, 'type': 'function',
                'function': {'name': 'audio_gen', 'arguments': '{"prompt":"unavailable"}'}}]}
            release.set()
            body, release = MediaModel.requests.get(timeout=8)
            message = next(msg['content'] for msg in body['messages']
                           if msg.get('tool_call_id') == call_id)
            expected = 'Reduce concurrency' if attempt < 2 else 'Stop retrying'
            assert expected in message, message
        release.delta = {'content': 'The provider is at capacity. One clip remains unfinished.'}
        release.set()
        _, end = stream.wait('turn_end', turn=turn)
        assert end['status'] == 'completed' and 'unfinished' in end['final_text'], end
        assert model.audio_calls['unavailable'] == 3
        print('PASS: a fully refused batch allows an honest final response')
    finally:
        stream.close()
    assert call(endpoint, 'DELETE', route, user=user)[0] == 204
