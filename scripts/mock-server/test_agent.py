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
from test_fastcgi_api import wait_for_install
from server import MockServer, VISION_ANSWER


def call_tool(release, name, call_id=None, **args):
    call_id = call_id or name + '-fixture'
    release.delta = {'tool_calls': [{'index': 0, 'id': call_id, 'type': 'function',
                                      'function': {'name': name, 'arguments': json.dumps(args)}}]}
    release.set()
    body, next_reply = Model.requests.get(timeout=15)
    result = next(item['content'] for item in body['messages']
                  if item.get('role') == 'tool' and item.get('tool_call_id') == call_id)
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
        finally:
            process.terminate()
            try:
                process.wait(timeout=8)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()


if __name__ == '__main__':
    main()
