"""Exercise a partial audio batch through the real Chat model request loop."""
from collections import Counter
import io
import json
from pathlib import Path
import threading
import wave

import test_fastcgi_ask_user as harness


class MediaModel(harness.Model):
    def do_POST(self):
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
