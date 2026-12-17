"""Run Morph's real image, vision and video tools with local providers."""
import argparse
from contextlib import ExitStack
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / 'tests'))
from loopback_http import LoopbackHTTPServer
from test_fastcgi_ask_user import EventStream, Model, request
from test_fastcgi_api import call, wait_for_install
from server import MockServer, VISION_ANSWER


def call_tool(release, name, call_id=None, *, expect_error=None, **args):
    call_id = call_id or name + '-fixture'
    release.delta = {'tool_calls': [{'index': 0, 'id': call_id, 'type': 'function',
                                      'function': {'name': name, 'arguments': json.dumps(args)}}]}
    release.set()
    body, next_reply = Model.requests.get(timeout=15)
    result = next(item['content'] for item in body['messages']
                  if item.get('role') == 'tool' and item.get('tool_call_id') == call_id)
    if expect_error:
        assert result.startswith('tool error:') and expect_error in result, result[:500]
        return next_reply, result
    outcome = json.loads(result)
    assert outcome.get('ok'), result[:500]
    return next_reply, outcome


def generate(release, name, **args):
    next_reply, outcome = call_tool(release, name, **args)
    artifact, = outcome['artifacts']
    assert artifact['kind'] == {'img_gen': 'image', 'vid_gen': 'video'}[name]
    return next_reply, Path(artifact['path'])


def exercise(root, user, endpoint):
    session = request(endpoint, '/api/sessions', {'name': 'Local media'}, user)['id']
    stream = EventStream(endpoint, session, user)
    try:
        stream.wait('snapshot')
        request(endpoint, f'/api/sessions/{session}/turns',
                {'prompt': 'Create and check a poster, animate it, then use both files for a second clip.'}, user)
        _, release = Model.requests.get(timeout=10)
        release, poster = generate(release, 'img_gen', prompt='Night tram', size='2048x2048')
        release, review = call_tool(release, 'img_qa', file_path=str(poster),
                                    prompt='Does this poster meet the brief?')
        assert review['data']['text'] == VISION_ANSWER, review
        release, clip = generate(release, 'vid_gen', prompt='Move closer',
                                 reference_images=[str(poster)], duration=4, ratio='16:9',
                                 resolution='480p')
        release, mixed = generate(release, 'vid_gen', call_id='vid-mixed', prompt='Pull back',
                                  reference_images=[str(poster)], reference_videos=[str(clip)],
                                  duration=4, ratio='16:9', resolution='480p')
        release.delta = {'content': 'Local media complete.'}
        release.set()
        stream.wait('turn_end')
        assert clip.is_file() and poster.is_file() and mixed.is_file() and mixed != clip
        history = [json.loads(line) for line in (root / 'trace.jsonl').read_text().splitlines()]
        submits = [item for item in history if item['event'] == 'submit']
        assert [item['route'] for item in submits] == ['/images/generations',
                                                       '/chat/completions',
                                                       '/contents/generations/tasks',
                                                       '/contents/generations/tasks'], history
        _, vision, first, second = submits
        sha = hashlib.sha256(poster.read_bytes()).hexdigest()
        assert history[1]['sha256'] == sha and vision['model'] == 'mock-vision', history
        assert vision['references'] == first['references'] == second['references'] == [sha]
        video_sha = hashlib.sha256(clip.read_bytes()).hexdigest()
        assert second['video_references'] == [video_sha]
        upload, = [x for x in history if x['event'] == 'upload']
        assert upload['sha256'] == video_sha
        assert [x['id'] for x in history if x['event'] == 'delete'] == [upload['id']]
        polls = [x for x in history if x['event'] == 'poll']
        assert [x['id'] for x in polls if x['status'] == 'succeeded'] == [
            first['id'], second['id']]
        meta = json.loads(subprocess.check_output([
            'ffprobe', '-v', 'error', '-show_entries', 'stream=codec_name,width,height,duration',
            '-of', 'json', str(clip)]))['streams'][0]
        assert meta['codec_name'] == 'h264' and float(meta['duration']) == 4, meta
        print('PASS: img_gen -> img_qa -> vid_gen -> mixed image and video references -> cleanup', meta)
    finally:
        stream.close()


def exercise_text_run(user, endpoint):
    session = request(endpoint, '/api/sessions', {'name': 'Canvas text'}, user)['id']
    stream = EventStream(endpoint, session, user)
    try:
        stream.wait('snapshot')
        turn = request(endpoint, f'/api/sessions/{session}/turns',
                       {'prompt': 'Write a short scene.', 'canvas_create': True}, user)['turn_id']
        _, reply = Model.requests.get(timeout=10)
        reply, saved = call_tool(reply, 'canvas_create', revision='0', request_id='scene',
                                 operations=[dict(op='add_generation', modality='text',
                                                  prompt='喜鹊飞上枝头惬意的场景')])
        node = saved['data']['changes'][0]['node_id']
        args = dict(request_id='x' * 96, revision=saved['data']['revision'], node_ids=[node])
        reply, started = call_tool(reply, 'canvas_run', 'start-scene', **args)
        assert started['data']['run_id'] == args['request_id']
        assert started['data']['node_id'] == node and '喜鹊' in started['data']['input'], started
        reply.delta = {'content': 'A magpie settles on a sunlit branch.'}
        reply.set()
        stream.wait('turn_end', turn=turn)
        route = f'/api/canvas/{session}'
        status, _, data = call(endpoint, 'GET', route + '/runs', user=user)
        assert status == 200, data
        run, = json.loads(data)['items']
        assert run['value']['status'] == 'completed' and run['value']['turn_id'] == turn, run
        status, _, data = call(endpoint, 'GET', route, user=user)
        assert status == 200, data
        card, = json.loads(data)['nodes'][0]['meta']['items']
        assert len(card['versions']) == 1 and card['output_text'] == reply.delta['content'], card
        print('PASS: one call starts a text run and Chat saves the final answer once')
    finally:
        stream.close()


def exercise_canvas_recovery(root, user, endpoint):
    session = request(endpoint, '/api/sessions', {'name': 'Canvas recovery'}, user)['id']
    stream = EventStream(endpoint, session, user)
    route = f'/api/canvas/{session}'

    def read(path):
        status, _, raw = call(endpoint, 'GET', route + path, user=user)
        assert status == 200, raw
        return json.loads(raw)

    def image_calls():
        return sum(json.loads(line).get('route') == '/images/generations'
                   for line in (root / 'trace.jsonl').read_text().splitlines())

    try:
        before = image_calls()
        stream.wait('snapshot')
        turn = request(endpoint, f'/api/sessions/{session}/turns',
                       {'prompt': 'Generate two storyboard frames on this canvas.'}, user)['turn_id']
        body, reply = Model.requests.get(timeout=10)
        tools = {entry['function']['name']: entry['function'] for entry in body['tools']}
        assert 'all target node_ids together' in tools['canvas_run']['description']
        reply, saved = call_tool(reply, 'canvas_create', revision='0', request_id='cards',
                                operations=[dict(op='add_generation', modality='image',
                                                 prompt=prompt) for prompt in ('Dawn', 'Dusk')])
        revision = saved['data']['revision']
        nodes = [change['node_id'] for change in saved['data']['changes']]
        reply, plan = call_tool(reply, 'canvas_plan', revision=revision,
                               request_id='preview', node_ids=nodes)
        assert plan['data']['total'] == 2
        first = dict(request_id='first', revision=revision, node_ids=nodes[:1])
        second = dict(request_id='second', revision=revision, node_ids=nodes[1:])
        reply, started = call_tool(reply, 'canvas_run', 'start-first', **first)
        assert started['data']['run_id'] == 'first' and started['data']['node_id'] == nodes[0]
        assert 'img_gen' in started['data']['input'], started
        assert read('/runs/first')['value']['steps'][0]['status'] == 'running'
        reply, _ = generate(reply, 'img_gen', call_id='draw-first', prompt='Dawn', model_key='')
        reply, busy = call_tool(reply, 'canvas_run', 'premature', expect_error='run_id=first',
                                **second)
        assert '0/1' in busy and 'canvas_result' in busy and 'view=assets' in busy, busy
        assert len(read('/runs')['items']) == 1 and image_calls() == before + 1
        reply, assets = call_tool(reply, 'canvas_inspect', 'assets', view='assets')
        asset, = assets['data']['items']
        choice = dict(run_id='first', node_id=nodes[0], asset_id=asset['id'])
        reply, done = call_tool(reply, 'canvas_result', 'retain', **choice)
        assert done['data']['value']['status'] == 'completed'
        reply, replay = call_tool(reply, 'canvas_result', 'retain-again', **choice)
        assert replay['data'] == done['data']
        reply, replay = call_tool(reply, 'canvas_run', 'same-request', **first)
        assert replay['data']['value']['status'] == 'completed'
        reply, _ = call_tool(reply, 'canvas_run', 'stale', expect_error='revision', **second)
        reply, board = call_tool(reply, 'canvas_inspect', 'refresh')
        second['revision'] = board['data']['revision']
        reply, _ = call_tool(reply, 'canvas_run', 'duplicate', expect_error='already recorded',
                            **dict(second, request_id='duplicate', node_ids=nodes))
        assert len(read('/runs')['items']) == 1 and image_calls() == before + 1
        reply, _ = call_tool(reply, 'canvas_run', 'start-second', **second)
        reply, _ = generate(reply, 'img_gen', call_id='draw-second', prompt='Dusk', model_key='')
        reply.delta = {'content': 'Both frames are ready.'}
        reply.set()
        stream.wait('turn_end', turn=turn)
        runs = read('/runs')['items']
        assert len(runs) == 2 and image_calls() == before + 2, runs
        assert all(r['value']['turn_id'] == turn and r['value']['status'] == 'completed'
                   for r in runs), runs
        items = {i['id']: i for i in read('')['nodes'][0]['meta']['items']}
        assert all(len(items[n]['versions']) == 1 for n in nodes)
        assert len({items[n]['versions'][0]['file_id'] for n in nodes}) == 2
        print('PASS: busy recovery, replay and two verified Canvas results in one Chat turn')
    finally:
        stream.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('binary', type=Path, nargs='?', default=ROOT / 'build/bin/morph-fastcgi')
    args = parser.parse_args()
    with ExitStack() as stack:
        root = Path(stack.enter_context(tempfile.TemporaryDirectory(prefix='morph-mock-')))
        text = stack.enter_context(LoopbackHTTPServer(('127.0.0.1', 0), Model))
        media = stack.enter_context(MockServer(0, root, image_delay=0, queue_delay=.2, video_delay=1))
        for service in (text, media):
            threading.Thread(target=service.serve_forever, daemon=True).start()
            stack.callback(service.shutdown)
        config = root / 'mock.toml'
        config.write_text(f'''[general]
output_dir = "{root}/output"
[memory]
enabled = false
[features]
hooks = false
[permissions]
access = "full"
approval = "never"
reviewer = "user"
[model.text]
provider = "openai"
model = "local-script"
api_base = "http://127.0.0.1:{text.server_port}/v1"
api_key_env = "MORPH_MOCK_KEY"
retry_count = 0
''' + (HERE / 'media.toml').read_text().replace('http://127.0.0.1:9900', media.base))
        endpoint = root / 'fcgi.sock'
        env = dict(HOME=str(root), PATH=os.environ['PATH'], MORPH_FCGI_CONFIG=str(config),
                   MORPH_FCGI_DB=str(root / 'web.db'), MORPH_FCGI_RUNTIME_DIR=str(root / 'runtime'),
                   MORPH_FCGI_OUTPUT_DIR=str(root / 'output'), MORPH_FCGI_TRUST_HDR='X-Remote-User',
                   MORPH_FCGI_LISTEN='unix:' + str(endpoint), MORPH_FCGI_WORKERS='3',
                   MORPH_FCGI_STREAM_THREADS='1', MORPH_FCGI_LOG_FILE=str(root / 'fcgi.log'),
                   MORPH_MOCK_KEY='mock-only')
        stderr = root / 'stderr.log'
        log = stack.enter_context(stderr.open('w'))
        process = subprocess.Popen([str(args.binary.resolve())], env=env, cwd=root,
                                   stdout=log, stderr=log)
        try:
            user = wait_for_install(endpoint, process, stderr)['user_id']
            exercise(root, user, endpoint)
            exercise_text_run(user, endpoint)
            exercise_canvas_recovery(root, user, endpoint)
        finally:
            process.terminate()
            try:
                process.wait(timeout=8)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()


if __name__ == '__main__':
    main()
