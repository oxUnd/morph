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
            failures = getattr(self.server, 'image_failures', {})
            error = failures.get(data['prompt']) or failures.get(data['model'])
            if error:
                self.send_response(error[0])
                self.send_header('Content-Type', 'application/json')
                self.end_headers()
                detail = {'code': error[1]}
                if len(error) > 2:
                    detail['param'] = error[2]
                self.wfile.write(json.dumps({'error': detail}).encode())
                return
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


def verify_image_batch_recovery(call, endpoint, user, model):
    session = harness.request(endpoint, '/api/sessions', {'name': 'Independent outputs'}, user)['id']
    route = f'/api/sessions/{session}'
    stream = harness.EventStream(endpoint, session, user)
    model.image_calls = queue.Queue()
    pro = 'doubao-seedream-5-0-pro-260628'
    flash = 'doubao-seedream-5-0-flash-260915'
    other = 'doubao-seedream-5-0-260128'
    policy = 'OutputImageSensitiveContentDetected'
    model.image_failures = {'cover': (400, policy)}

    def begin(prompt):
        turn = harness.request(endpoint, route + '/turns', {'prompt': prompt}, user)['turn_id']
        body, release = MediaModel.requests.get(timeout=8)
        return turn, body, release

    def dispatch(release, batch):
        release.delta = {'tool_calls': [
            {'index': i, 'id': ident, 'type': 'function',
             'function': {'name': name, 'arguments': json.dumps(args)}}
            for i, (ident, name, args) in enumerate(batch)]}
        release.set()
        body, release = MediaModel.requests.get(timeout=12)
        results = {m['tool_call_id']: m['content'] for m in body['messages']
                   if m['role'] == 'tool'}
        assert all(key in results for key, _, _ in batch), list(results)
        return results, release

    def finish(release, text):
        release.delta = {'content': text}
        release.set()
        _, end = stream.wait('turn_end', turn=turn)
        assert end['status'] == 'completed' and end['execution_rc'] == 0, end
        assert model.image_calls.empty() and MediaModel.requests.empty()

    def image(ident, prompt, key=''):
        args = {'prompt': prompt, 'size': '2k'}
        if key is not None:
            args['model_key'] = key
        return ident, 'img_gen', args

    try:
        turn, body, release = begin('Create a cover and thirteen pages, then a separate map.')
        plan = next(t['function'] for t in body['tools'] if t['function']['name'] == 'plan')
        spec = plan['parameters']['properties']
        assert 'reserve_media' in spec['command']['enum'] and spec['outputs']['maxItems'] == 32
        reserve = dict(command='reserve_media', outputs=[dict(tool='img_gen', prompt='map')])
        invalid = dict(command='reserve_media', outputs=[
            dict(tool='img_gen', prompt='unregistered'), dict(tool='img_gen', prompt=' ')])
        result, release = dispatch(release, [('invalid-plan', 'plan', invalid)])
        assert 'outputs[1].prompt' in result['invalid-plan'] and model.image_calls.empty()
        result, release = dispatch(release, [('reserve', 'plan', reserve)])
        assert 'Outputs registered' in result['reserve'], result['reserve']
        prompts = ['cover'] + [f'page {i}' for i in range(13)]
        batch = [image(f'page-{i}', prompt) for i, prompt in enumerate(prompts)]
        result, release = dispatch(release, batch)
        assert policy in result['page-0'] and 'Continue independent' in result['page-0']
        assert sorted(model.image_calls.get_nowait()[1] for _ in batch) == sorted(prompts)
        paths = {Path(json.loads(result[key])['artifacts'][0]['path']) for key, _, _ in batch[1:]}
        assert len(paths) == 13 and all(path.is_file() for path in paths)
        reserve['outputs'][0]['prompt'] = 'rewritten cover'
        result, release = dispatch(release, [('late', 'plan', reserve)])
        assert 'cannot be registered' in result['late'], result['late']
        result, release = dispatch(release, [image('retry', 'cover', 'closed'),
                                             image('rewrite', 'rewritten cover'),
                                             image('invalid', 'unregistered'),
                                             image('independent', 'map')])
        for ident in ('retry', 'rewrite', 'invalid'):
            assert 'No new operation' in result[ident], result[ident]
        assert json.loads(result['independent'])['ok'], result['independent']
        assert model.image_calls.get_nowait()[1] == 'map'
        finish(release, 'Thirteen pages and a map saved. Cover blocked by content review.')

        turn, body, release = begin('Check which of these images were delivered.')
        history = str([m['content'] for m in body['messages'] if m['role'] == 'tool'])
        assert policy in history and all(p.name in history for p in paths)
        finish(release, 'The cover was blocked. All other files were delivered.')
        print('PASS: one refusal preserves thirteen files, subsequent work and next-turn context')

        model.image_failures = {pro: (404, 'ModelNotOpen'), other: (400, 'ModelNotFound'),
                                flash: (403, 'InvalidEndpointOrModel.ModelNotOpen')}
        turn, body, release = begin('Use any available model for the illustrations.')
        batch = [image(f'probe-{i}', f'art {i}', '' if i % 2 else None) for i in range(8)]
        result, release = dispatch(release, batch)
        assert all('unavailable' in result[key] for key, _, _ in batch), result['probe-0']
        assert any('model_key="closed"' in result[key] for key, _, _ in batch)
        assert model.image_calls.get_nowait()[0] == pro and model.image_calls.empty()
        for name, key, expected in [('second', 'closed', other), ('third', 'seedream_flash', flash)]:
            result, release = dispatch(release, [image(name, 'art 0', key)])
            assert 'unavailable' in result[name], result[name]
            hint = 'model_key="seedream_flash"' if name == 'second' else 'No configured alternative'
            assert hint in result[name], result[name]
            assert model.image_calls.get_nowait()[0] == expected and model.image_calls.empty()
        batch = [image(f'retry-{i}', 'art 0', key)
                 for i, key in enumerate(['', 'closed', 'seedream_flash'])]
        result, release = dispatch(release, batch)
        assert all('No new operation' in result[key] for key, _, _ in batch)
        finish(release, 'All three configured models were unavailable. No images generated.')
        print('PASS: unavailable upstreams receive one submission each across concurrent aliases')

        model.image_failures = {'scene': (400, 'InvalidParameter', 'size')}
        turn, body, release = begin('Make a landscape scene.')
        result, release = dispatch(release, [image('wrong-size', 'scene')])
        assert 'size was rejected' in result['wrong-size'], result['wrong-size']
        assert model.image_calls.get_nowait()[1] == 'scene'
        model.image_failures = {}
        changed = image('changed', 'scene')
        changed[2].update(seed=4, size='4k')
        result, release = dispatch(release, [image('new-prompt', 'rewrite scene'), changed])
        for key in ('new-prompt', 'changed'):
            assert 'correct only size' in result[key], result[key]
        assert model.image_calls.empty()
        corrected = image('correct-size', 'scene')
        corrected[2]['size'] = '4k'
        result, release = dispatch(release, [corrected])
        assert json.loads(result['correct-size'])['ok']
        assert model.image_calls.get_nowait()[1] == 'scene'
        result, release = dispatch(release, [image('duplicate', 'scene')])
        assert 'No new operation' in result['duplicate'], result['duplicate']
        finish(release, 'The original scene was saved after correcting the size.')
        print('PASS: only the rejected setting changes and successful corrections are retained')

        model.image_failures = {'text': (400, 'InvalidParameter', 'prompt')}
        turn, body, release = begin('Draw a title and a separate scene.')
        result, release = dispatch(release, [image('bad-prompt', 'text'), image('sun', 'sun')])
        assert 'Do not rewrite' in result['bad-prompt'] and json.loads(result['sun'])['ok']
        assert sorted(model.image_calls.get_nowait()[1] for _ in range(2)) == ['sun', 'text']
        result, release = dispatch(release, [image('try-rewrite', 'changed title')])
        assert 'No new operation' in result['try-rewrite']
        finish(release, 'The title prompt was rejected. The sun image was saved.')

        model.image_failures = {}
        turn, body, release = begin('Try the default model in this new turn.')
        result, release = dispatch(release, [image('fresh', 'art 0')])
        assert json.loads(result['fresh'])['ok'] and model.image_calls.get_nowait()[0] == pro
        finish(release, 'The default model is available again.')
    finally:
        stream.close()
        del model.image_calls, model.image_failures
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
