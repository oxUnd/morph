"""Verify session pagination/history, JSON escaping, request ids, and limits."""
import base64
import http.client
import http.server
from concurrent.futures import ThreadPoolExecutor
from loopback_http import LoopbackHTTPServer
import json
import os
from pathlib import Path
import socket
import sqlite3
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import time
import hashlib
import urllib.parse

import test_fastcgi_ask_user as harness
from test_fastcgi_canvas_api import verify_canvas_workspace, verify_canvas_tools, verify_canvas_runs
from test_fastcgi_session_titles import verify_session_titles
from test_fastcgi_canvas_clipboard import verify_canvas_clipboard
from test_fastcgi_input_resources import verify_input_resources
from test_fastcgi_media_info import verify_media_info
from test_fastcgi_media_limits import (MediaModel, verify_audio_limits, verify_image_corrections,
                                       verify_image_batch_recovery)

FCGI_MAX_BODY_BYTES = 4 * 1024 * 1024


def call(endpoint, method, route, payload=None, user='', query='',
         content_length=None, extra=None, binary=False):
    body = payload if isinstance(payload, bytes) else (
        b'' if payload is None else json.dumps(payload).encode())
    params = {
        'REQUEST_METHOD': method,
        'REQUEST_URI': route,
        'PATH_INFO': route.split('?', 1)[0],
        'SCRIPT_NAME': '',
        'QUERY_STRING': query,
        'CONTENT_TYPE': 'application/json',
        'CONTENT_LENGTH': str(len(body) if content_length is None
                              else content_length),
        'HTTP_X_REMOTE_USER': user,
    }
    if extra:
        params.update(extra)

    encoded = b''
    for key, value in params.items():
        key, value = key.encode(), value.encode()

        def length(n):
            return bytes([n]) if n < 128 else struct.pack('!I', n | 0x80000000)

        encoded += length(len(key)) + length(len(value)) + key + value
    with socket.socket(socket.AF_UNIX) as client:
        client.settimeout(10)
        client.connect(str(endpoint))
        client.sendall(harness.record(1, struct.pack('!HB5x', 1, 0)) +
                       harness.record(4, encoded) + harness.record(4))
        for offset in range(0, len(body), 60000):
            client.sendall(harness.record(5, body[offset:offset + 60000]))
        client.sendall(harness.record(5))
        output = b''
        while True:
            _, kind, _, size, padding, _ = struct.unpack(
                '!BBHHBB', harness.read_exact(client, 8))
            data = harness.read_exact(client, size + padding)[:size]
            if kind == 6:
                output += data
            if kind == 3:
                break
    head_bytes, raw_bytes = output.split(b'\r\n\r\n', 1)
    head, raw = head_bytes.decode(), raw_bytes if binary else raw_bytes.decode()
    lines = head.split('\r\n')
    status = next(int(line.split()[1]) for line in lines
                  if line.startswith('Status:'))
    headers = {}
    for line in lines[1:]:
        if ':' in line:
            key, value = line.split(':', 1)
            headers[key.strip().lower()] = value.strip()
    return status, headers, raw


def wait_for_install(endpoint, process, stderr):
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        if endpoint.exists():
            try:
                return harness.request(endpoint, '/api/install',
                                       {'username': 'apitest',
                                        'password': 'test-password-123'})
            except (OSError, AssertionError, json.JSONDecodeError):
                pass
        assert process.poll() is None, stderr.read_text()
        time.sleep(.05)
    raise AssertionError('FastCGI server did not start')


def verify_paused_video(endpoint, files, video, cookie):
    """Hold a real gateway reader past the FastCGI socket write timeout."""
    nginx = shutil.which('nginx')
    if not nginx:
        print('nginx unavailable, paused video gateway check omitted')
        return

    root = endpoint.parent
    listener = root / 'video.sock'
    config = root / 'nginx.conf'
    config.write_text(f'''daemon off;
master_process off;
pid nginx.pid;
error_log stderr;
events {{}}
http {{
    access_log off;
    client_body_temp_path client_temp;
    proxy_temp_path proxy_temp;
    fastcgi_temp_path fastcgi_temp;
    scgi_temp_path scgi_temp;
    uwsgi_temp_path uwsgi_temp;
    server {{
        listen "unix:{listener}";
        location / {{
            fastcgi_pass "unix:{endpoint}";
            fastcgi_param REQUEST_METHOD $request_method;
            fastcgi_param DOCUMENT_URI $uri;
            fastcgi_param QUERY_STRING $query_string;
        }}
    }}
}}
''')
    with subprocess.Popen([nginx, '-p', str(root), '-c', str(config), '-e', 'stderr']) as proxy:
        try:
            deadline = time.monotonic() + 5
            with socket.socket(socket.AF_UNIX) as client:
                client.settimeout(10)
                while True:
                    try:
                        client.connect(str(listener))
                        break
                    except (FileNotFoundError, ConnectionRefusedError):
                        assert proxy.poll() is None and time.monotonic() < deadline
                        time.sleep(.02)
                client.sendall((
                    f'GET {files}/content?root=workspace&path={video.name} HTTP/1.1\r\n'
                    f'Host: localhost\r\nCookie: {cookie}\r\n'
                    'Range: bytes=1024-\r\nConnection: close\r\n\r\n').encode())
                with http.client.HTTPResponse(client) as response:
                    response.begin()
                    size = video.stat().st_size
                    assert response.status == 206, response.status
                    assert response.getheader('Content-Range') == f'bytes 1024-{size - 1}/{size}'
                    assert response.length == size - 1024
                    first = response.read(4096)
                    time.sleep(6)
                    assert first + response.read() == video.read_bytes()[1024:]
        finally:
            proxy.terminate()
    print('PASS: paused video range resumes through nginx with every byte intact')


def verify_file_streaming(endpoint, files, workspace, login, other_auth):
    auth = login('apitest', 'test-password-123')
    token = auth['HTTP_AUTHORIZATION'][7:]
    data = b'0123456789abcdefghijklmnopqrstuvwxyz'
    (workspace / 'range #fixture.mp4').write_bytes(data)
    query = urllib.parse.urlencode({'root': 'workspace', 'path': 'range #fixture.mp4'})
    status, headers, raw = call(endpoint, 'GET', files + '/meta', query=query,
                               extra={**auth, 'HTTPS': 'on'})
    assert status == 200, (status, raw)
    metadata = json.loads(raw)
    cookie = headers['set-cookie']
    assert f'Path={files}/content' in cookie, cookie
    assert all(flag in cookie for flag in ['HttpOnly', 'SameSite=Strict', 'Secure']), cookie
    cookie_auth = {'HTTP_COOKIE': cookie.split(';', 1)[0]}
    assert token not in metadata['stream_url'], metadata
    assert metadata['mime'] == 'video/mp4', metadata
    for extension, mime in [('wav', 'audio/wav'), ('mp3', 'audio/mpeg'),
                            ('ogg', 'audio/ogg'), ('pcm', 'audio/pcm'),
                            ('heic', 'image/heic'), ('heif', 'image/heif')]:
        name = f'audio-fixture.{extension}'
        (workspace / name).write_bytes(data)
        audio_query = urllib.parse.urlencode({'root': 'workspace', 'path': name})
        status, _, raw = call(endpoint, 'GET', files + '/meta', query=audio_query, extra=auth)
        assert status == 200 and json.loads(raw)['mime'] == mime, (status, raw)
        status, audio_headers, audio_bytes = call(endpoint, 'GET', files + '/content',
            query=audio_query, extra={**auth, 'HTTP_RANGE': 'bytes=2-6'}, binary=True)
        assert status == 206 and audio_bytes == data[2:7], (status, audio_bytes)
        assert audio_headers['content-type'] == mime, audio_headers
        assert audio_headers['x-accel-buffering'] == ('yes' if mime.startswith('audio/') else 'no')
    assert urllib.parse.parse_qs(urllib.parse.urlsplit(metadata['stream_url']).query) == \
        urllib.parse.parse_qs(query), metadata
    for header, expected, content_range in [
            ('bytes=2-6', data[2:7], 'bytes 2-6/36'),
            ('bytes=30-', data[30:], 'bytes 30-35/36'),
            ('bytes=-4', data[-4:], 'bytes 32-35/36'),
            ('bytes=34-999', data[34:], 'bytes 34-35/36'),
            ('bytes=-999', data, 'bytes 0-35/36')]:
        status, headers, raw = call(endpoint, 'GET', files + '/content', query=query,
            extra={**cookie_auth, 'HTTP_RANGE': header, 'HTTP_IF_RANGE': ''}, binary=True)
        assert status == 206 and raw == expected, (header, status, raw)
        assert headers['accept-ranges'] == 'bytes', headers
        assert headers['x-accel-buffering'] == 'yes', headers
        assert headers['content-range'] == content_range, headers
        assert int(headers['content-length']) == len(expected), headers
    for header in ['bytes=36-', 'bytes=4-2', 'bytes=-0', 'bytes=oops',
                   'bytes=184467440737095516160-']:
        status, headers, raw = call(endpoint, 'GET', files + '/content', query=query,
            extra={**cookie_auth, 'HTTP_RANGE': header}, binary=True)
        assert status == 416 and raw == b'', (header, status, raw)
        assert headers['content-range'] == 'bytes */36', headers
    for extra in [{'HTTP_RANGE': 'items=0-1'}, {'HTTP_RANGE': 'bytes=0-1,4-5'},
                  {'HTTP_RANGE': 'bytes=2-6', 'HTTP_IF_RANGE': '"old-version"'}]:
        status, _, raw = call(endpoint, 'GET', files + '/content', query=query,
                              extra={**cookie_auth, **extra}, binary=True)
        assert status == 200 and raw == data, (status, raw)
    status, headers, raw = call(endpoint, 'HEAD', files + '/content', query=query,
                               extra={**cookie_auth, 'HTTP_RANGE': 'bytes=2-6'}, binary=True)
    assert status == 200 and raw == b'' and int(headers['content-length']) == len(data)
    status, _, raw = call(endpoint, 'GET', files + '/content', query=query,
                         extra={**cookie_auth, 'HTTP_AUTHORIZATION': 'Bearer invalid'})
    assert status == 401, (status, raw)
    for route in ['/api/me', '/api/sessions', files + '/meta']:
        status, _, raw = call(endpoint, 'GET', route, query=query, extra=cookie_auth)
        assert status == 401, (route, status, raw)
    status, _, raw = call(endpoint, 'GET', files + '/content', query=query, extra=other_auth)
    assert status == 404, (status, raw)
    status, _, raw = call(endpoint, 'GET', files + '/content', query=query,
        extra={'HTTP_COOKIE': 'morph_file=' + other_auth['HTTP_AUTHORIZATION'][7:]})
    assert status == 404, (status, raw)
    status, _, raw = call(endpoint, 'GET', files + '/content',
        query='root=output&path=result.txt',
        extra={**cookie_auth, 'HTTP_RANGE': 'bytes=0-2'}, binary=True)
    assert status == 206 and raw == b'gen', (status, raw)
    video = workspace / 'range-large.mp4'
    with video.open('wb') as large:
        large.seek(9 * 1024 * 1024 - len(data))
        large.write(data)
    verify_paused_video(endpoint, files, video, cookie_auth['HTTP_COOKIE'])
    status, headers, raw = call(endpoint, 'GET', files + '/content',
        query='root=workspace&path=range-large.mp4',
        extra={**cookie_auth, 'HTTP_RANGE': 'bytes=9000000-9000031'}, binary=True)
    assert status == 206 and raw == bytes(32), (status, len(raw))
    assert headers['content-range'] == 'bytes 9000000-9000031/9437184', headers
    (workspace / 'range-empty.mp4').touch()
    status, _, raw = call(endpoint, 'GET', files + '/content',
        query='root=workspace&path=range-empty.mp4',
        extra={**cookie_auth, 'HTTP_RANGE': 'bytes=0-'})
    assert status == 416 and raw == '', (status, raw)
    status, _, raw = call(endpoint, 'POST', '/api/logout', extra=auth)
    assert status == 204, (status, raw)
    status, _, raw = call(endpoint, 'GET', files + '/content', query=query, extra=cookie_auth)
    assert status == 401, (status, raw)
    for name in ['range #fixture.mp4', 'range-large.mp4', 'range-empty.mp4']:
        (workspace / name).unlink()
    print('PASS: authenticated native media, byte ranges, HEAD, confinement and revocation')


def mention_files(endpoint, files, user, query=''):
    status, _, raw = call(endpoint, 'GET', files + '/mentions', user=user, query=query)
    assert status == 200, (status, raw)
    return json.loads(raw)


def verify_file_operations(endpoint, files, workspace, output, user, other_auth):
    def meta(path, root="workspace"):
        status, _, raw = call(endpoint, "GET", files + "/meta", user=user,
                              query=urllib.parse.urlencode(dict(root=root, path=path)))
        assert status == 200, (status, raw)
        return json.loads(raw)

    def transfer(items, path, operation="copy", root="workspace", expected=200):
        body = dict(operation=operation, items=items, destination=dict(root=root, path=path))
        status, _, raw = call(endpoint, "POST", files + "/transfer", body, user)
        assert status == expected, (status, raw)
        return json.loads(raw)

    folder = workspace / "operations"
    folder.mkdir()
    (folder / "target").mkdir()
    source = folder / "note.txt"
    listing = "root=workspace&path=operations"
    version = json.loads(call(endpoint,"GET",files,user=user,query=listing)[2])["version"]
    source.write_text("original")
    assert call(endpoint, "GET", files, user=user, query=listing+"&snapshot="+version)[0] == 409
    older = folder / "earlier.txt"
    older.write_text("older")
    os.utime(older, (1000, 1000))
    recent = call(endpoint, "GET", files, user=user, query=listing+"&newest=1&limit=2")
    assert [f["name"] for f in json.loads(recent[2])["items"]] == ["target", "note.txt"]
    older.unlink()
    item = meta("operations/note.txt")
    route = files + "/tags"
    assert call(endpoint, "GET", route, extra=other_auth)[0] == 403
    tags = [dict(name="Review", color="#8877bb", members=[item["file_id"]])]
    revision = json.loads(call(endpoint, "GET", route, user=user)[2])["revision"]
    payload = dict(revision=revision, tags=tags)
    status, _, raw = call(endpoint, "POST", route, payload, user)
    assert status == 200 and json.loads(raw) == dict(revision=revision+1, tags=tags), (status, raw)
    assert call(endpoint, "POST", route, payload, user)[0] == 409
    assert call(endpoint, "POST", route, dict(revision=revision+1, tags=tags*2), user)[0] == 400
    assert json.loads(call(endpoint, "GET", route, user=user)[2])["tags"] == tags
    transfer([item], "../", expected=400)
    transfer([dict(item, path=item["path"]+"\x00other")], "", expected=400)
    assert transfer([dict(item, restore_name="../outside")], "", "move")[0]["error"] == "invalid"
    transfer([item]*257, "", expected=413)
    result = transfer([item, dict(item, version="old"), dict(item, path="/outside")],
                      "operations/target")
    assert result == [{"path": "operations/target/note.txt"}, {"error": "conflict"},
                      {"error": "invalid"}], result
    saved = json.loads(call(endpoint, "GET", route, user=user)[2])
    copy_id = meta("operations/target/note.txt")["file_id"]
    assert copy_id != item["file_id"] and saved["tags"][0]["members"] == [item["file_id"], copy_id]
    assert call(endpoint, "POST", route, dict(revision=saved["revision"], tags=[]), user)[0] == 200
    duplicate = transfer([item], "operations/target")
    assert duplicate[0]["path"].endswith("note_1.txt"), duplicate
    assert transfer([item], "", "move", "output") == [{"path": "note.txt"}]
    assert not source.exists() and (output / "note.txt").read_text() == "original"
    assert meta("note.txt", "output")["file_id"] == item["file_id"]
    nested = meta("operations/target")
    assert transfer([nested], "operations/target")[0]["error"] == "invalid"
    assert transfer([nested], "", root="output") == [{"path": "target"}]
    assert (output / "target/note.txt").read_text() == "original"
    (folder / "target/link").symlink_to(output)
    assert "error" in transfer([meta("operations/target")], "", root="output")[0]
    assert not list(output.glob(".morph-stage-*"))
    assert not (output / "target_1").exists()
    assert call(endpoint, "POST", files + "/transfer", {}, extra=other_auth)[0] == 403
    def post(path, body, query="", expected=200):
        status, _, raw = call(endpoint, "POST", files + path, body, user, query=query)
        assert status == expected, (path, status, raw)
        return json.loads(raw)

    target = dict(root="workspace", path="operations")
    job = dict(request_id="1"*32, operation="mkdir", destination=target, items=[dict(name="temp")])
    assert post("/commands", job)["request_id"] == job["request_id"]
    for _ in range(100):
        status, _, raw = call(endpoint, "GET", files+"/jobs/"+job["request_id"], user=user)
        assert status == 200, (status, raw)
        if json.loads(raw)["done"]:
            break
        time.sleep(.02)
    assert json.loads(raw)["results"] == [dict(path="operations/temp")], raw
    assert post("/transfer", job) == [dict(path="operations/temp")]
    post("/transfer", dict(job, items=[dict(name="other")]), expected=409)
    rename = dict(request_id="2"*32, operation="rename",
                  items=[dict(meta("operations/temp"), restore_name="renamed")])
    assert post("/transfer", rename) == [dict(path="operations/renamed")]
    assert meta("operations/temp")["file_id"] == meta("operations/renamed")["file_id"]
    post("/transfer", dict(operation="trash", request_id="3"*32, items=[meta("operations/renamed")]))
    assert not (folder/"renamed").exists()
    for key in (4, 5, 6):
        result = post("/transfer", dict(operation="reverse", request_id=str(key)*32,
                                        original=str(key-1)*32))
        assert "path" in result[0] and (folder/"renamed").exists() == (key != 5), result
    part = b"a" * (4*1024*1024)
    upload = dict(target, request_id="a"*32, name="complete.bin", size=len(part)+1)
    chunk = "/uploads/" + upload["request_id"]
    assert post("/uploads", upload)["offset"] == 0
    assert call(endpoint, "GET", files + "/mentions", extra=other_auth)[0] == 403
    assert not any(item["name"] == "complete.bin" for item in
                   mention_files(endpoint, files, user, "limit=50")["items"])
    assert call(endpoint, "POST", files+chunk, b"", extra=other_auth)[0] == 403
    post(chunk, part, "offset=0&sha256=bad", 400)
    checksum = hashlib.sha256(part).hexdigest()
    assert post(chunk, part, "offset=0&sha256="+checksum)["offset"] == len(part)
    assert post("/uploads", upload)["offset"] == len(part)
    assert not (folder/upload["name"]).exists()
    post(chunk, b"x", "offset=0&sha256="+checksum, 409)
    post(chunk, b"x", f"offset={len(part)}&sha256="+hashlib.sha256(b"x").hexdigest())
    for _ in range(2):
        assert post(chunk, b"", "finish=1")["done"]
    assert (folder/upload["name"]).read_bytes() == part+b"x"
    for number, key in enumerate(("c", "d"), 1):
        post("/uploads", dict(upload, request_id=key*32, size=0))
        saved = post("/uploads/"+key*32, b"", "finish=1")
        assert saved["final_name"] == f"complete_{number}.bin", saved
    assert (folder/upload["name"]).read_bytes() == part+b"x"
    post("/uploads", dict(upload, request_id="b"*32, name="cancel.bin"))
    assert post("/uploads/"+"b"*32, b"", "cancel=1")["cancelled"]
    post("/uploads/"+"b"*32, b"", "finish=1", 404)
    names = [item["name"] for item in mention_files(endpoint, files, user, "limit=50")["items"]]
    for name in ("complete.bin", "complete_1.bin", "complete_2.bin"):
        assert names.count(name) == 1, names
    assert "cancel.bin" not in names, names
    # A new inode at an old upload path must not inherit its provenance.
    (folder / "complete_2.bin").rename(folder / "kept.bin")
    (folder / "complete_2.bin").write_bytes(b"replacement")
    names = [item["name"] for item in mention_files(endpoint, files, user, "limit=50")["items"]]
    assert "complete_2.bin" not in names and "kept.bin" not in names, names


def verify_file_times(endpoint, files, folder, user):
    fixture = folder / 'file-times.txt'
    fixture.write_text('timestamps')
    query = urllib.parse.urlencode({'root': 'workspace', 'path': 'demo/file-times.txt'})
    status, _, raw = call(endpoint, 'GET', files + '/meta', query=query, user=user)
    metadata = json.loads(raw)
    assert status == 200 and 'created_at' in metadata, (status, raw)
    info = fixture.stat()
    created = metadata['created_at']
    assert created is None or created > 0, metadata
    if hasattr(info, 'st_birthtime'):
        assert created == int(info.st_birthtime), (metadata, info)
    assert metadata['modified_at'] == int(info.st_mtime), metadata

    modified = int(info.st_mtime) + 120
    os.utime(fixture, (info.st_atime, modified))
    fixture.chmod(0o600)
    status, _, raw = call(endpoint, 'GET', files + '/meta', query=query, user=user)
    changed = json.loads(raw)
    assert status == 200 and changed['created_at'] == created, (status, raw)
    assert changed['modified_at'] == modified, changed
    query = urllib.parse.urlencode({'root': 'workspace', 'path': 'demo'})
    status, _, raw = call(endpoint, 'GET', files, query=query, user=user)
    listed = next(item for item in json.loads(raw)['items'] if item['name'] == fixture.name)
    assert status == 200 and listed['created_at'] == created, (status, listed)
    assert listed['modified_at'] == modified, listed


def verify_video_clip(endpoint, files, user, workspace, database):
    ffmpeg = shutil.which('ffmpeg')
    ffprobe = shutil.which('ffprobe')
    assert ffmpeg and ffprobe, 'FastCGI video tests require ffmpeg and ffprobe'
    with tempfile.TemporaryDirectory(prefix='morph-video-fixture-') as temporary:
        source = Path(temporary) / 'source.mp4'
        subprocess.run([
            ffmpeg, '-v', 'error', '-f', 'lavfi', '-i',
            'color=red:size=160x96:rate=20:duration=1', '-f', 'lavfi', '-i',
            'color=green:size=160x96:rate=20:duration=1', '-f', 'lavfi', '-i',
            'color=blue:size=160x96:rate=20:duration=1', '-f', 'lavfi', '-i',
            'sine=frequency=440:duration=3', '-filter_complex',
            '[0:v][1:v][2:v]concat=n=3:v=1:a=0[v]', '-map', '[v]', '-map', '3:a',
            '-c:v', 'libx264', '-pix_fmt', 'yuv420p', '-c:a', 'aac', str(source)
        ], check=True, capture_output=True, timeout=10)
        content = source.read_bytes()
        options = {'name': 'source-clip-1.200-1.700s.mp4', 'clip_start': '1.2',
                   'clip_end': '1.7', 'crop_x': '25', 'crop_y': '25',
                   'crop_width': '50', 'crop_height': '50'}

        def clip(changes=None, body=content):
            return call(endpoint, 'POST', files, body, user,
                        query=urllib.parse.urlencode(dict(options, **(changes or {}))),
                        extra={'CONTENT_TYPE': 'application/octet-stream'})

        status, _, raw = clip()
        assert status == 201, (status, raw)
        metadata = json.loads(raw)
        assert metadata['mime'] == 'video/mp4', metadata
        saved = workspace / metadata['path']
        assert [item.name for item in saved.parent.iterdir()] == [metadata['name']]
        assert saved.read_bytes() != content, 'clip must be an encoded video, not the source'
        info = json.loads(subprocess.check_output([
            ffprobe, '-v', 'error', '-show_entries',
            'stream=codec_type,width,height:format=duration', '-of', 'json', str(saved)
        ], timeout=5))
        video = next(item for item in info['streams'] if item['codec_type'] == 'video')
        assert (video['width'], video['height']) == (80, 48), info
        assert any(item['codec_type'] == 'audio' for item in info['streams']), info
        assert abs(float(info['format']['duration']) - .5) < .1, info
        pixel = subprocess.check_output([
            ffmpeg, '-v', 'error', '-i', str(saved), '-frames:v', '1',
            '-vf', 'scale=1:1', '-f', 'rawvideo', '-pix_fmt', 'rgb24', 'pipe:1'
        ], timeout=5)
        assert len(pixel) == 3 and pixel[1] > pixel[0] + 50 and pixel[1] > pixel[2] + 50, pixel
        def process(operation, inputs, expected=201, **settings):
            status, _, raw = call(endpoint, 'POST', files + '/process',
                                  dict(operation=operation, files=inputs, **settings), user)
            assert status == expected, (operation, status, raw)
            if status == 201:
                result = json.loads(raw)
                path = workspace / result['path']
                assert path.is_file() and path.stat().st_size == result['size_bytes'] > 0
                return result

        def tracks(item):
            return json.loads(subprocess.check_output([
                ffprobe, '-v', 'error', '-show_entries', 'stream=codec_type,duration',
                '-of', 'json', str(workspace / item['path'])], timeout=5))['streams']

        original = saved.read_bytes()
        sound = process('extract_audio', [metadata])
        assert [t['codec_type'] for t in tracks(sound)] == ['audio']
        status, _, raw = call(endpoint, 'POST', files, content, user, query='name=main.mp4',
                              extra={'CONTENT_TYPE': 'application/octet-stream'})
        assert status == 201, raw
        main = json.loads(raw)
        for operation in ('replace_audio', 'mix_audio', 'add_audio'):
            result = process(operation, [main, sound])
            streams = tracks(result)
            assert [s['codec_type'] for s in streams] == (
                ['video', 'audio', 'audio'] if operation == 'add_audio' else ['video', 'audio'])
            assert abs(float(streams[0]['duration']) - 3) < .1, streams
        replaced = process('replace_audio', [metadata, main])
        assert abs(float(tracks(replaced)[1]['duration']) - .5) < .15
        assert process('extract_frame', [main], start_time=1)['mime'] == 'image/png'
        assert process('convert_video', [main])['mime'] == 'video/mp4'
        cut = process('trim_video', [main], start_time=1, duration=1)
        assert abs(float(tracks(cut)[0]['duration']) - 1) < .1
        joined = process('merge_video', [main, cut])
        assert abs(float(tracks(joined)[0]['duration']) - 4) < .15
        assert saved.read_bytes() == original
        before = set((workspace / 'uploads').iterdir())
        process('replace_audio', [main], 400)
        process('extract_audio', [dict(main, version='stale')], 409)
        process('extract_frame', [main], 400, start_time=100)
        process('convert_video', [sound], 400)
        process('unknown', [main], 400)
        assert set((workspace / 'uploads').iterdir()) == before
        print('PASS: local media editing without a model, source retention and rollback')
        before = set((workspace / 'uploads').iterdir())
        for changes in [
                {'clip_start': '-1'}, {'clip_start': 'nan'}, {'clip_end': 'inf'},
                {'clip_start': '2', 'clip_end': '1'}, {'clip_end': '4'},
                {'clip_start': '3', 'clip_end': '3.5'}, {'clip_start': ''},
                {'crop_x': '90'}, {'crop_width': '0'}, {'crop_height': 'nan'},
                {'name': 'not-mp4.webm'}]:
            status, _, raw = clip(changes)
            assert status == 400, (changes, status, raw)
        for invalid in [b'not a video', b'#EXTM3U\nfile:///etc/passwd\n']:
            status, _, raw = clip(body=invalid)
            assert status == 400, (status, raw)
        assert set((workspace / 'uploads').iterdir()) == before, 'failed clips must clean up'
        status, _, raw = call(endpoint, 'GET', '/api/me/quota', user=user)
        assert status == 200, (status, raw)
        used = json.loads(raw)['storage']['used_bytes']
        with sqlite3.connect(database) as web_database:
            web_database.execute(
                "UPDATE fcgi_quota_profiles SET storage_bytes=? WHERE name='admin'",
                (used + len(content) + 1,))
        try:
            status, _, raw = clip()
            assert status == 429 and json.loads(raw)['error'] == 'storage_quota_exceeded', raw
            assert set((workspace / 'uploads').iterdir()) == before
            status, _, raw = call(endpoint, 'GET', '/api/me/quota', user=user)
            assert status == 200 and json.loads(raw)['storage']['used_bytes'] == used, raw
        finally:
            with sqlite3.connect(database) as web_database:
                web_database.execute(
                    "UPDATE fcgi_quota_profiles SET storage_bytes=-1 WHERE name='admin'")
        return metadata



def verify_response_sharing(endpoint, session, response_id, workspace, owner_auth, other_auth):
    route = f'/api/sessions/{session}/responses/{response_id}/share'
    status, _, raw = call(endpoint, 'POST', route, {})
    assert status == 401, (status, raw)
    for method in ('GET', 'POST', 'DELETE'):
        status, _, raw = call(endpoint, method, route, {} if method == 'POST' else None, extra=other_auth)
        assert status == 404, (method, status, raw)
    status, _, raw = call(endpoint, 'GET', route, extra=owner_auth)
    assert status == 200 and json.loads(raw) is None, (status, raw)
    for auth in ({}, owner_auth, {'HTTP_AUTHORIZATION': 'Share shr_invalid'}):
        status, _, raw = call(endpoint, 'GET', '/api/public/share', extra=auth)
        assert status == 404, (status, raw)
    (workspace.parent / 'share-secret.txt').write_text('private fixture sentinel')
    os.link(workspace.parent / 'share-secret.txt', workspace / 'share-hardlink')
    for reference in ({'root': 'workspace', 'path': '../core.db'},
                      {'root': 'workspace', 'path': 'demo'},
                      {'root': 'workspace', 'path': 'escape'},
                      {'root': 'workspace', 'path': 'escape-dir/secret.txt'},
                      {'root': 'workspace', 'path': 'share-hardlink'},
                      {'root': 'workspace', 'path': 'pipe'}):
        status, _, raw = call(endpoint, 'POST', route, {'files': [reference]}, extra=owner_auth)
        assert status in (400, 403, 404), (reference, status, raw)
    status, _, raw = call(endpoint, 'POST', route, {'files': [{}] * 17}, extra=owner_auth)
    assert status == 400, (status, raw)
    with (workspace / 'share-large.bin').open('wb') as large:
        large.truncate(8 * 1024 * 1024 + 1)
    status, _, raw = call(endpoint, 'POST', route,
        {'files': [{'root': 'workspace', 'path': 'share-large.bin'}]}, extra=owner_auth)
    assert status == 413, (status, raw)
    stale = response_id[:-1] + ('0' if response_id[-1] != '0' else '1')
    status, _, raw = call(endpoint, 'POST', route.replace(response_id, stale), {}, extra=owner_auth)
    assert status == 409, (status, raw)
    image = base64.b64decode('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+aP9sAAAAASUVORK5CYII=')
    (workspace / 'shared.png').write_bytes(image)
    payload = {'content': 'Do not trust client content',
               'files': [{'root': 'workspace', 'path': 'shared.png'}]}
    status, _, raw = call(endpoint, 'POST', route, payload, extra=owner_auth)
    assert status == 200, (status, raw)
    share = json.loads(raw)
    assert share['id'].startswith('shr_') and len(share['id']) == 68, share
    credential = {'HTTP_AUTHORIZATION': 'Share ' + share['id']}
    status, headers, raw = call(endpoint, 'GET', '/api/public/share', extra=credential)
    assert status == 200, (status, raw)
    assert headers['cache-control'] == 'no-store', headers
    assert headers['referrer-policy'] == 'no-referrer', headers
    assert headers['x-content-type-options'] == 'nosniff', headers
    assert 'noindex' in headers['x-robots-tag'], headers
    snapshot = json.loads(raw)
    assert snapshot['content'] == 'Attachments are available.', snapshot
    assert set(snapshot) == {'content', 'files', 'created_at'}, snapshot.keys()
    assert base64.b64decode(snapshot['files'][0]['data']) == image
    assert 'stream_url' not in raw and 'generation' not in raw
    (workspace / 'shared.png').write_bytes(b'changed after sharing')
    status, _, raw = call(endpoint, 'GET', '/api/public/share', extra=credential)
    assert status == 200 and json.loads(raw) == snapshot, (status, raw)
    status, _, raw = call(endpoint, 'POST', route, {}, extra=owner_auth)
    assert status == 200 and json.loads(raw)['id'] == share['id'], (status, raw)
    status, _, raw = call(endpoint, 'GET', f'/api/sessions/{session}', extra=credential)
    assert status == 401, (status, raw)
    status, _, raw = call(endpoint, 'POST', '/api/public/share', {}, extra=credential)
    assert status == 404, (status, raw)
    status, _, raw = call(endpoint, 'DELETE', route, extra=owner_auth)
    assert status == 204, (status, raw)
    status, _, raw = call(endpoint, 'GET', '/api/public/share', extra=credential)
    assert status == 404, (status, raw)
    status, _, raw = call(endpoint, 'POST', route, {}, extra=owner_auth)
    assert status == 200, (status, raw)
    replacement = json.loads(raw)['id']
    assert replacement != share['id']
    (workspace / 'shared.png').unlink()
    (workspace / 'share-large.bin').unlink()
    (workspace / 'share-hardlink').unlink()
    (workspace.parent / 'share-secret.txt').unlink()
    return replacement


def main():
    binary = Path(sys.argv[1]).resolve()
    model = LoopbackHTTPServer(('127.0.0.1', 0), MediaModel)
    model.daemon_threads = True
    threading.Thread(target=model.serve_forever, daemon=True).start()
    process = None
    try:
        with tempfile.TemporaryDirectory(prefix='morph-fcgi-api-') as temp:
            root = Path(temp)
            database = root / 'test.db'
            endpoint = root / 'server.sock'
            config = root / 'config.toml'
            config.write_text(f'''[general]
output_dir = "{root}/output"
[memory]
enabled = false
[permissions]
access = "full"
approval = "never"
reviewer = "user"
[features]
hooks = false
[model.text]
provider = "openai"
model = "api-test"
api_base = "http://127.0.0.1:{model.server_port}/v1"
api_key_env = "MORPH_API_TEST_KEY"
retry_count = 0
models = ["alternate"]
[model.text.alternate]
model = "canvas-alternate-text"
api_key = "canvas-alternate-test-key"
context_limit = 64000
max_tokens = 1024
[model.image]
provider = "volcengine"
adapter = "volcengine-images"
model = "doubao-seedream-5-0-pro-260628"
api_base = "http://127.0.0.1:{model.server_port}/v1"
api_key_env = "MORPH_API_TEST_KEY"
models = ["closed", "seedream_flash"]
[model.image.seedream_flash]
model = "doubao-seedream-5-0-flash-260915"
[model.image.closed]
model = "doubao-seedream-5-0-260128"
[model.video]
model = "doubao-seedance-2-0-mini-260615"
api_base = "http://127.0.0.1:{model.server_port}/v1"
api_key = "video-controls-test-key"
[model.audio]
provider = "volcengine"
model = "doubao-seed-audio-1-5-261128"
api_base = "http://127.0.0.1:{model.server_port}/v1"
api_key = "audio-controls-test-key"
''')
            if os.environ.get('MORPH_FCGI_TEST_DATABASE_URL'):
                with config.open('a') as database_config:
                    database_config.write('\n[database]\ndriver = "postgresql"\n'
                                          'url_env = "MORPH_FCGI_TEST_DATABASE_URL"\n'
                                          'tls_mode = "disable"\n')
            env = dict(os.environ,
                       MORPH_FCGI_CONFIG=str(config), MORPH_FCGI_RUNTIME_DIR=str(root / "runtime"),
                       MORPH_FCGI_DB=str(database),
                       MORPH_FCGI_LISTEN='unix:' + str(endpoint),
                       MORPH_FCGI_WORKERS='2',
                       MORPH_FCGI_TRUST_HDR='X-Remote-User',
                       MORPH_FCGI_ALLOW_SIGNUP='1',
                       MORPH_FCGI_RUNTIME_MIN_WORKERS='1',
                       MORPH_FCGI_RUNTIME_MAX_WORKERS='1',
                       MORPH_FCGI_RUNTIME_QUEUE_MAX='2',
                       MORPH_FCGI_LOG_FILE=str(root / 'server.log'),
                       MORPH_FCGI_OUTPUT_DIR=str(root / 'output'),
                       MORPH_API_TEST_KEY='local-test',
                       HOME=str(root))
            with (root / 'stderr.log').open('w') as log:
                process = subprocess.Popen([str(binary)], env=env,
                                           stdout=log, stderr=log)
                admin = wait_for_install(endpoint, process, root / 'stderr.log')
                user = admin['user_id']
                status, _, raw = call(endpoint, 'GET', '/api/skills', user=user)
                assert status == 200, (status, raw)
                skills = json.loads(raw)['skills']
                assert any(item['name'] == 'morph-usage' for item in skills), skills
                assert all('body' not in item and 'skill_dir' not in item for item in skills)
                name = 'quote " and \\ slash\nnewline'
                status, _, raw = call(
                    endpoint, 'POST', '/api/sessions',
                    {'name': name, 'model': 'demo'}, user)
                assert status == 201, (status, raw)
                session = json.loads(raw)['id']
                status, _, raw = call(
                    endpoint, 'POST', '/api/sessions',
                    {'name': 'second'}, user)
                assert status == 201, (status, raw)

                status, _, raw = call(endpoint, 'GET', '/api/sessions',
                                      user=user)
                data = json.loads(raw)
                match = [item for item in data['items']
                         if item['id'] == session]
                assert match and match[0]['name'] == name, data

                status, _, raw = call(endpoint, 'GET', '/api/sessions',
                                      query='limit=1', user=user)
                data = json.loads(raw)
                assert data['limit'] == 1 and data['has_more'] is True, data
                assert len(data['items']) == 1, data
                status, _, raw = call(endpoint, 'GET', '/api/sessions',
                                      query='limit=1&offset=1', user=user)
                data = json.loads(raw)
                assert data['offset'] == 1 and data['has_more'] is False, data
                assert len(data['items']) == 1, data

                renamed = 'renamed "quoted"'
                status, _, raw = call(
                    endpoint, 'PATCH', f'/api/sessions/{session}',
                    {'name': renamed}, user)
                assert status == 200, (status, raw)
                status, _, raw = call(endpoint, 'GET', '/api/sessions',
                                      user=user)
                data = json.loads(raw)
                match = [item for item in data['items']
                         if item['id'] == session]
                assert match and match[0]['name'] == renamed, data

                status, _, raw = call(
                    endpoint, 'GET', f'/api/sessions/{session}/messages',
                    user=user)
                data = json.loads(raw)
                assert status == 200 and data['items'] == [], (status, data)
                assert data['has_more'] is False, data

                status, _, raw = call(endpoint, 'GET', f'/api/sessions/{session}/messages',
                                      query='limit=50&file_refs=1', user=user)
                assert status == 200 and json.loads(raw)['items'] == [], (status, raw)
                status, _, raw = call(endpoint, 'GET', f'/api/sessions/{session}/messages',
                                      query='file_refs=2', user=user)
                assert status == 400, (status, raw)
                for query in ['limit=0', 'limit=201', 'offset=-1', 'offset=bogus',
                              'offset=999999999999999999999999999999999999']:
                    status, _, raw = call(endpoint, 'GET', f'/api/sessions/{session}/artifacts',
                                          query=query, user=user)
                    assert status == 400, (status, raw)

                status, headers, raw = call(
                    endpoint, 'GET', '/api/health',
                    extra={'HTTP_X_REQUEST_ID': 'test-req-1'}, user=user)
                assert status == 200, raw
                assert headers.get('x-request-id') == 'test-req-1', headers
                health = json.loads(raw)
                assert health['metrics']['requests_total'] >= 1, health

                # The browser omits the name for new chats. Runtime generates
                # unique names even when an older chat is called "New chat".
                status, _, raw = call(endpoint, 'POST', '/api/sessions',
                                      {'name': 'New chat', 'model': 'default'}, user)
                assert status == 201, (status, raw)
                created = []
                for _ in range(3):
                    status, _, raw = call(endpoint, 'POST', '/api/sessions',
                                          {'model': 'default'}, user)
                    assert status == 201, (status, raw)
                    created.append(json.loads(raw))
                with ThreadPoolExecutor(max_workers=4) as workers:
                    pending = [workers.submit(call, endpoint, 'POST', '/api/sessions',
                                              {'model': 'default'}, user) for _ in range(4)]
                    for future in pending:
                        status, _, raw = future.result()
                        assert status == 201, (status, raw)
                        created.append(json.loads(raw))
                assert len({item['id'] for item in created}) == 7, created
                assert len({item['name'] for item in created}) == 7, created
                for item in created:
                    status, _, raw = call(endpoint, 'GET', f"/api/sessions/{item['id']}", user=user)
                    assert status == 200 and json.loads(raw)['name'] == item['name'], (status, raw)
                status, _, raw = call(endpoint, 'GET', '/api/sessions', user=user)
                listed = {item['id'] for item in json.loads(raw)['items']}
                assert status == 200 and all(item['id'] in listed for item in created), raw

                status, _, raw = call(
                    endpoint, 'POST', '/api/sessions',
                    content_length=FCGI_MAX_BODY_BYTES + 1, user=user)
                assert status == 413, (status, raw)
                status, _, raw = call(
                    endpoint, 'POST', '/api/sessions',
                    content_length='abc', user=user)
                assert status == 413, (status, raw)
                # File manager protocol: arbitrary workspace formats, original
                # absolute history links, output mounts and confined downloads.
                workspace = root / 'runtime' / user / 'workspace'
                folder = workspace / 'demo'
                folder.mkdir()
                (folder / 'agents').mkdir()
                contents = {'page.html': '<h1>preview</h1>',
                            '报告 #1.md': '# report\n',
                            'data.json': '{"ok":true}',
                            'image.svg': '<svg xmlns="http://www.w3.org/2000/svg"/>'}
                for filename, text in contents.items():
                    (folder / filename).write_text(text)
                output = root / 'output' / user
                output.mkdir(exist_ok=True, parents=True)
                (output / 'result.txt').write_text('generated')
                files = f'/api/sessions/{session}/files'
                verify_file_times(endpoint, files, folder, user)
                # Upload raw bytes, including empty/binary files and bodies
                # larger than the JSON limit. Preserve names without trusting
                # client paths or allowing replacement of existing uploads.
                def upload(name, content=b'', identity=user, **options):
                    return call(endpoint, 'POST', files, content, identity,
                                query=urllib.parse.urlencode({'name': name}),
                                extra={'CONTENT_TYPE': 'application/octet-stream'},
                                **options)

                uploaded = []
                for content in [b'', b'\x00\xff\x80binary\r\n', b'x' * (FCGI_MAX_BODY_BYTES + 1)]:
                    status, _, raw = upload('报告 #1.txt', content)
                    assert status == 201, (status, raw)
                    item = json.loads(raw)
                    assert item['name'] == '报告 #1.txt' and item['root'] == 'workspace', item
                    assert item['size_bytes'] == len(content), item
                    assert item['path'].startswith('uploads/upload_'), item
                    assert (workspace / item['path']).read_bytes() == content
                    uploaded.append(item)
                    status, _, downloaded = call(endpoint, 'GET', files + '/content',
                        query=urllib.parse.urlencode({'root': 'workspace', 'path': item['path']}),
                        user=user, binary=True)
                    assert status == 200 and downloaded == content, (status, len(downloaded))
                assert len({item['path'] for item in uploaded}) == 3, uploaded
                for query in ('limit=0', 'limit=51', 'uploads=-1', 'artifacts=invalid'):
                    assert call(endpoint, 'GET', files + '/mentions', user=user, query=query)[0] == 400
                head = mention_files(endpoint, files, user, 'limit=2')
                assert head['has_more'] and head['uploads'] == 2 and head['artifacts'] == 0, head
                tail = mention_files(endpoint, files, user, 'limit=2&uploads=2')
                assert not tail['has_more'] and tail['uploads'] == 3, tail
                assert {item['path'] for item in head['items'] + tail['items']} == {
                    item['path'] for item in uploaded}
                other_files = f"/api/sessions/{created[0]['id']}/files"
                assert not mention_files(endpoint, other_files, user)['items']
                uploaded_clip = verify_video_clip(endpoint, files, user, workspace, database)
                for name in ['', '.', '..', '../escape.txt', '/tmp/escape', 'folder/file',
                             'folder\\file', 'nul\x00.txt', 'line\n.txt', 'a' * 241]:
                    status, _, raw = upload(name, b'denied')
                    assert status == 400, (name, status, raw)
                status, _, raw = upload('too-large.bin', content_length=64 * 1024 * 1024 + 1)
                assert status == 413, (status, raw)
                status, _, raw = upload('bad-length.bin', content_length='abc')
                assert status == 413, (status, raw)
                status, _, raw = upload('unauthorized.txt', identity='')
                assert status == 401, (status, raw)
                before = set((workspace / 'uploads').iterdir())
                status, _, raw = upload('incomplete.txt', b'partial', content_length=100)
                assert status == 500, (status, raw)
                assert set((workspace / 'uploads').iterdir()) == before
                status, _, raw = call(endpoint, 'POST', files, {'name': 'wrong-body'}, user)
                assert status == 400, (status, raw)
                # Reject an attacker-controlled upload-directory symlink.
                (workspace / 'uploads').rename(workspace / 'saved-uploads')
                (workspace / 'uploads').symlink_to(root, target_is_directory=True)
                status, _, raw = upload('escape.txt', b'not written')
                assert status == 500, (status, raw)
                assert not (root / 'escape.txt').exists()
                (workspace / 'uploads').unlink()
                (workspace / 'saved-uploads').rename(workspace / 'uploads')

                # Uploads, including clips, count against cumulative storage.
                # Concurrent requests must reserve before accepting bytes.
                def storage_usage():
                    status, _, raw = call(endpoint, 'GET', '/api/me/quota', user=user)
                    assert status == 200, (status, raw)
                    return json.loads(raw)['storage']['used_bytes']

                used = storage_usage()
                retained = sum(item.stat().st_size for item in
                               (workspace / 'uploads').glob('*/*') if item.is_file())
                assert used == retained, (used, retained)
                with sqlite3.connect(database) as web_database:
                    web_database.execute(
                        "UPDATE fcgi_quota_profiles SET storage_bytes=? WHERE name='admin'",
                        (used + 16,))
                try:
                    before = set((workspace / 'uploads').iterdir())
                    with ThreadPoolExecutor(max_workers=2) as workers:
                        results = list(workers.map(
                            lambda name: upload(name, b'x' * 11),
                            ['quota-first.txt', 'quota-second.txt']))
                    assert sorted(status for status, _, _ in results) == [201, 429], results
                    assert storage_usage() == used + 11
                    assert len(set((workspace / 'uploads').iterdir()) - before) == 1
                    for status, _, raw in results:
                        if status == 429:
                            assert json.loads(raw)['error'] == 'storage_quota_exceeded', raw
                    before = set((workspace / 'uploads').iterdir())
                    status, _, raw = upload('quota-denied.txt', b'x' * 6)
                    assert status == 429, (status, raw)
                    assert set((workspace / 'uploads').iterdir()) == before
                    status, _, raw = upload('quota-partial.txt', b'x', content_length=4)
                    assert status == 500, (status, raw)
                    assert storage_usage() == used + 11
                    assert set((workspace / 'uploads').iterdir()) == before
                    status, _, raw = upload('quota-exact.txt', b'x' * 5)
                    assert status == 201, (status, raw)
                    assert storage_usage() == used + 16
                    status, _, raw = upload('quota-empty.txt')
                    assert status == 201, (status, raw)
                    assert storage_usage() == used + 16
                    status, _, raw = upload('quota-full.txt', b'x')
                    assert status == 429, (status, raw)
                    print('PASS: upload storage accounting, concurrent quota enforcement and rollback')
                finally:
                    with sqlite3.connect(database) as web_database:
                        web_database.execute(
                            "UPDATE fcgi_quota_profiles SET storage_bytes=-1 WHERE name='admin'")

                query = urllib.parse.urlencode({'root': 'workspace', 'path': 'demo', 'limit': 2})
                status, _, raw = call(endpoint, 'GET', files, query=query, user=user)
                listing = json.loads(raw)
                assert status == 200 and listing['has_more'], (status, raw)
                assert listing['items'][0]['type'] == 'directory', listing
                assert listing['items'][0]['path'] == 'demo/agents', listing
                for filename, text in contents.items():
                    query = urllib.parse.urlencode({'path': f'demo/{filename}'})
                    status, _, raw = call(endpoint, 'GET', files + '/meta', query=query, user=user)
                    metadata = json.loads(raw)
                    assert status == 200 and metadata['name'] == filename, (status, raw)
                    assert metadata['path'] == f'demo/{filename}', metadata
                    status, headers, raw = call(endpoint, 'GET', files + '/content', query=query, user=user)
                    assert status == 200 and raw == text, (status, raw)
                    assert headers['x-content-type-options'] == 'nosniff', headers
                    assert headers['content-security-policy'] == 'sandbox', headers
                    assert 'filename*=UTF-8' in headers['content-disposition'], headers
                    query = urllib.parse.urlencode({'path': str(folder / filename)})
                    status, _, raw = call(endpoint, 'GET', files + '/meta', query=query, user=user)
                    assert status == 200, (status, raw)
                query = urllib.parse.urlencode({'root': 'output', 'path': 'result.txt'})
                status, _, raw = call(endpoint, 'GET', files + '/content', query=query, user=user)
                assert status == 200 and raw == 'generated', (status, raw)
                status, _, raw = call(endpoint, 'GET', files + '/meta', query=query, user=user)
                original_version = json.loads(raw)['version']
                info = (output / 'result.txt').stat()
                os.utime(output / 'result.txt', ns=(info.st_atime_ns, info.st_mtime_ns + 1))
                status, _, raw = call(endpoint, 'GET', files + '/meta', query=query, user=user)
                assert status == 200 and json.loads(raw)['version'] != original_version, raw
                with (workspace / 'large.bin').open('wb') as large:
                    large.truncate(9 * 1024 * 1024)
                status, _, raw = call(endpoint, 'GET', files + '/content',
                                      query='root=workspace&path=large.bin&preview=1', user=user)
                assert status == 413, (status, raw)
                outside = root / 'secret.txt'
                outside.write_text('not public')
                (workspace / 'escape').symlink_to(outside)
                (workspace / 'escape-dir').symlink_to(root, target_is_directory=True)
                os.mkfifo(workspace / 'pipe')
                for path in ['../secret.txt', str(outside), 'escape', 'escape-dir/secret.txt',
                             'pipe', str(root / 'runtime' / user / 'core.db')]:
                    query = urllib.parse.urlencode({'root': 'workspace', 'path': path})
                    status, _, raw = call(endpoint, 'GET', files + '/content', query=query, user=user)
                    assert status == 404, (path, status, raw)
                status, _, raw = call(endpoint, 'GET', files + '/meta', query='path=%00', user=user)
                assert status == 400, (status, raw)
                for attachment in [
                        {'root': 'workspace', 'path': '../secret.txt'},
                        {'root': 'workspace', 'path': str(outside)},
                        {'root': 'workspace', 'path': 'escape'},
                        {'root': 'workspace', 'path': 'pipe'},
                        {'root': 'workspace', 'path': 'demo'},
                        {'root': 'unknown', 'path': 'file'}]:
                    status, _, raw = call(endpoint, 'POST', f'/api/sessions/{session}/turns',
                                          {'prompt': 'Use file', 'attachments': [attachment]}, user)
                    assert status in (400, 403, 404), (attachment, status, raw)
                for attachments in [None, {}, ['bad'], [{'root': 'output', 'path': 'result.txt'}] * 17]:
                    status, _, raw = call(endpoint, 'POST', f'/api/sessions/{session}/turns',
                                          {'prompt': 'Use file', 'attachments': attachments}, user)
                    assert status == 400, (status, raw)
                # The same account can resume from Files in another session. The
                # completed upload still belongs to the session that started it.
                receipt_id = 'e' * 32
                spec = dict(request_id=receipt_id, root='workspace', path='', name='legacy.mov', size=0)
                assert call(endpoint, 'POST', files + '/uploads', spec, user)[0] == 200
                finish = other_files + '/uploads/' + receipt_id
                assert call(endpoint, 'POST', finish, b'', user, query='finish=1')[0] == 200
                assert not mention_files(endpoint, other_files, user)['items']
                assert 'legacy.mov' in [item['path'] for item in mention_files(endpoint, files, user)['items']]
                (workspace / 'copy.mov').write_bytes(b'')
                stream = harness.EventStream(endpoint, session, user)
                try:
                    display = 'Read the attachment\n\nAttached files:\n- [result.txt](morph-file://output/result.txt)'
                    original = uploaded[0]
                    encoded = urllib.parse.quote(original['path'])
                    display += f"\n- [original](morph-file://workspace/{encoded})"
                    display += "\n- [legacy](morph-file://workspace/legacy.mov)"
                    display += "\n- [copy](morph-file://workspace/copy.mov)"
                    status, _, raw = call(endpoint, 'POST', f'/api/sessions/{session}/turns',
                                          {'prompt': display, 'attachments': [
                                              {'root': 'output', 'path': 'result.txt'}, original,
                                              {'root': 'workspace', 'path': 'legacy.mov'},
                                              {'root': 'workspace', 'path': 'copy.mov'}]}, user)
                    assert status == 202, (status, raw)
                    turn = json.loads(raw)['turn_id']
                    body, release = harness.Model.requests.get(timeout=8)
                    assert str(output / 'result.txt') in json.dumps(body), body
                    model_text = next(item['content'] for item in body['messages']
                                      if item['role'] == 'user' and display in item.get('content', ''))
                    model_files = json.loads(model_text.split(
                        '\n\nAttached local files for file and media tools:\n')[-1])
                    assert model_files[0]['root'] == 'output', model_files
                    assert model_files[0]['relative_path'] == 'result.txt', model_files
                    upload_feedback = uploaded[1]
                    status, _, raw = call(endpoint, 'POST', f'/api/sessions/{session}/actions',
                        {'type': 'prompt', 'payload': {'turn_id': turn, 'text': 'Read uploaded bytes',
                         'expedite': False, 'attachments': [upload_feedback, uploaded_clip]}}, user)
                    assert status == 202, (status, raw)
                    feedback = 'Use the JSON too\n\nAttached files:\n- [data.json](morph-file://workspace/demo/data.json)'
                    status, _, raw = call(endpoint, 'POST', f'/api/sessions/{session}/actions',
                                          {'type': 'prompt', 'payload': {'turn_id': turn, 'text': feedback,
                                           'expedite': False, 'attachments': [{'root': 'workspace', 'path': 'demo/data.json'}]}}, user)
                    assert status == 202, (status, raw)
                    release.delta = {'tool_calls': [{'index': 0, 'id': 'read_attachment',
                        'type': 'function', 'function': {'name': 'file_info',
                        'arguments': json.dumps({'path': str(output / 'result.txt')})}}]}
                    release.set()
                    body, release = harness.Model.requests.get(timeout=8)
                    assert str(folder / 'data.json') in json.dumps(body), body
                    assert str(workspace / upload_feedback['path']) in json.dumps(
                        body, ensure_ascii=False), body['messages']
                    assert str(workspace / uploaded_clip['path']) in json.dumps(body), body['messages']
                    release.delta = {'content': 'Attachments are available.'}
                    release.set()
                    stream.wait('turn_end', turn=turn)
                    status, _, raw = call(endpoint, 'GET', f'/api/sessions/{session}/messages', user=user)
                    users = [item['content'] for item in json.loads(raw)['items'] if item['role'] == 'user']
                    assert any(text.startswith(display) for text in users), users
                    assert any(feedback in text for text in users), users
                finally:
                    stream.close()
                # Simulate an upgrade. Only an explicit attachment backed by an upload
                # can be imported. Ordinary output/workspace links stay out of the picker.
                with sqlite3.connect(database) as fixture:
                    fixture.execute("UPDATE fcgi_web_sessions SET uploads_before=NULL WHERE session_id=?",
                                    (session,))
                    fixture.execute("DELETE FROM fcgi_session_uploads WHERE session_id=? "
                                    "AND (file_id=? OR path='legacy.mov')", (session, original["file_id"]))
                    key = 'uploads:' + user
                    receipts = json.loads(fixture.execute(
                        "SELECT document FROM fcgi_file_state WHERE key=?", (key,)).fetchone()[0])
                    assert receipts[receipt_id].pop('session_id') == session
                    fixture.execute("UPDATE fcgi_file_state SET document=? WHERE key=?",
                                    (json.dumps(receipts), key))
                restored = mention_files(endpoint, files, user)
                paths = [item['path'] for item in restored['items']]
                assert paths.count(original['path']) == 1, paths
                assert paths.count('legacy.mov') == 1 and 'copy.mov' not in paths, paths
                assert 'result.txt' not in paths and 'demo/data.json' not in paths, paths
                with sqlite3.connect(database) as fixture:
                    assert fixture.execute("SELECT uploads_before FROM fcgi_web_sessions WHERE session_id=?",
                                           (session,)).fetchone() == (0,)
                assert mention_files(endpoint, files, user) == restored
                status, _, raw = call(endpoint, 'GET', files, user='')
                assert status == 401, (status, raw)
                status, _, raw = call(endpoint, 'POST', '/api/admin/invitations',
                                      {'max_uses': 1}, user=user)
                assert status == 201, (status, raw)
                invitation = json.loads(raw)['items'][0]['code']
                status, _, raw = call(endpoint, 'POST', '/api/signup',
                                      {'username': 'other-user', 'password': 'other-password',
                                       'invitation_code': invitation})
                assert status == 201, (status, raw)
                other = json.loads(raw)['user_id']
                status, _, raw = upload('other-user.txt', b'not written', identity=other)
                assert status == 404, (status, raw)
                status, _, raw = call(endpoint, 'GET', files, user=other)
                assert status == 404, (status, raw)
                # Authenticate two accounts without proxy identity injection.
                def login(username, password):
                    credential = base64.b64encode(f'{username}:{password}'.encode()).decode()
                    status, _, raw = call(endpoint, 'POST', '/api/login',
                                          extra={'HTTP_AUTHORIZATION': 'Basic ' + credential})
                    assert status == 200, (status, raw)
                    return {'HTTP_AUTHORIZATION': 'Bearer ' + json.loads(raw)['token']}

                admin_auth = login('apitest', 'test-password-123')
                other_auth = login('other-user', 'other-password')
                verify_session_titles(call, endpoint, user, admin_auth, other_auth)
                verify_canvas_workspace(call, endpoint, workspace, admin_auth, other_auth)
                verify_canvas_tools(call, endpoint, user, admin_auth, workspace)
                verify_canvas_runs(call, endpoint, admin_auth, user)
                verify_image_corrections(call, endpoint, user, model)
                verify_image_batch_recovery(call, endpoint, user, model)
                verify_audio_limits(call, endpoint, user, model)
                verify_file_streaming(endpoint, files, workspace, login, other_auth)
                verify_file_operations(endpoint, files, workspace, output, user, other_auth)
                # Response feedback is durable Web data, scoped to the authenticated owner.
                messages_path = f'/api/sessions/{session}/messages'
                status, _, raw = call(endpoint, 'GET', messages_path, extra=admin_auth)
                assert status == 200, (status, raw)
                history = json.loads(raw)['items']
                answer = next(item for item in history
                              if item.get('content') == 'Attachments are available.')
                response_id = answer['feedback_id']
                assert answer['feedback_rating'] is None, answer
                share_storage_before = storage_usage()
                shared_id = verify_response_sharing(endpoint, session, response_id, workspace, admin_auth, other_auth)
                share_storage_bytes = storage_usage() - share_storage_before
                feedback_path = f'/api/sessions/{session}/responses/{response_id}/feedback'
                status, _, raw = call(endpoint, 'PUT', feedback_path, {'rating': 'up'})
                assert status == 401, (status, raw)
                status, _, raw = call(endpoint, 'PUT', feedback_path, {'rating': 'up'}, extra=other_auth)
                assert status == 404, (status, raw)
                for invalid in [{}, {'rating': True}, {'rating': 'bad'}, {'rating': {}}]:
                    status, _, raw = call(endpoint, 'PUT', feedback_path, invalid, extra=admin_auth)
                    assert status == 400, (invalid, status, raw)
                for rating in ['up', 'down', None, 'up']:
                    status, _, raw = call(endpoint, 'PUT', feedback_path, {'rating': rating}, extra=admin_auth)
                    assert status == 200 and json.loads(raw)['rating'] == rating, (status, raw)
                    status, _, raw = call(endpoint, 'GET', messages_path, extra=admin_auth)
                    assert status == 200, (status, raw)
                    restored = next(item for item in json.loads(raw)['items']
                                    if item.get('feedback_id') == response_id)
                    assert restored['feedback_rating'] == rating, restored
                    status, _, raw = call(endpoint, 'GET', messages_path,
                                          query=f"before={answer['sequence_no'] + 1}&limit=1", extra=admin_auth)
                    assert status == 200, (status, raw)
                    assert json.loads(raw)['items'][0]['feedback_id'] == response_id, raw
                stale_id = response_id[:-1] + ('0' if response_id[-1] != '0' else '1')
                for identity, expected in [('invalid', 400), ('999999.' + response_id.split('.')[1], 404),
                                           (stale_id, 409)]:
                    status, _, raw = call(endpoint, 'PUT',
                        f'/api/sessions/{session}/responses/{identity}/feedback',
                        {'rating': 'down'}, extra=admin_auth)
                    assert status == expected, (identity, status, raw)
                question = next(item for item in history if item['role'] == 'user')
                question_id = str(question['sequence_no']) + '.' + response_id.split('.')[1]
                status, _, raw = call(endpoint, 'PUT',
                    f'/api/sessions/{session}/responses/{question_id}/feedback',
                    {'rating': 'up'}, extra=admin_auth)
                assert status == 400, (status, raw)
                status, _, raw = call(endpoint, 'GET', messages_path, extra=admin_auth)
                assert status == 200, (status, raw)
                restored = next(item for item in json.loads(raw)['items']
                                if item.get('feedback_id') == response_id)
                assert restored['feedback_rating'] == 'up', restored
                status, _, raw = call(endpoint, 'POST', '/api/sessions', {}, extra=other_auth)
                assert status == 201, (status, raw)
                other_session = json.loads(raw)
                # Ledger-backed totals include historical usage, independently of SSE/history.
                status, _, raw = call(endpoint, 'GET', '/api/admin/usage', extra=admin_auth)
                assert status == 200, (status, raw)
                baseline = json.loads(raw)
                assert baseline['complete'] and baseline['user_count'] == 2, baseline
                before_input = int(baseline['totals']['input_tokens'])
                before_output = int(baseline['totals']['output_tokens'])
                for identity, input_tokens, output_tokens in [(user, 100, 20), (other, 200, 30)]:
                    with sqlite3.connect(root / 'runtime' / identity / 'core.db') as ledger:
                        ledger.execute('INSERT INTO credit_events '
                                       '(user_id,session_id,kind,input_tokens,output_tokens,created_at) '
                                       'VALUES (?,?,?,?,?,?)',
                                       ('local', 'deleted-session', 'model_text', input_tokens,
                                        output_tokens, int(time.time())))
                for offset in (0, 1):
                    status, _, raw = call(endpoint, 'GET', '/api/admin/usage',
                                          query=f'limit=1&offset={offset}', extra=admin_auth)
                    assert status == 200, (status, raw)
                    usage = json.loads(raw)
                    assert usage['totals'] == {
                        'input_tokens': str(before_input + 300),
                        'output_tokens': str(before_output + 50),
                        'total_tokens': str(before_input + before_output + 350)}, usage
                    assert usage['complete'] and len(usage['items']) == 1, usage
                    assert usage['has_more'] is (offset == 0), usage
                    assert 'password_hash' not in raw and str(root) not in raw, raw
                status, _, raw = call(endpoint, 'GET', '/api/admin/usage')
                assert status == 401, (status, raw)
                status, _, raw = call(endpoint, 'GET', '/api/admin/usage', extra=other_auth)
                assert status == 403, (status, raw)
                status, _, raw = call(endpoint, 'GET', '/api/admin/usage',
                                      query='limit=0', extra=admin_auth)
                assert status == 400, (status, raw)
                day_start = int(time.time()) // 86400 * 86400
                status, _, raw = call(endpoint, 'GET', '/api/admin/usage',
                                      query=f'from={day_start}&until={day_start + 86400}&year=2024',
                                      extra=admin_auth)
                assert status == 200, (status, raw)
                dated = json.loads(raw)
                assert dated['totals']['total_tokens'] == str(before_input + before_output + 350), dated
                assert len(dated['daily']) == 1 and len(dated['activity']) == 366, dated
                assert dated['timezone'] == 'UTC' and dated['year'] == 2024, dated
                for invalid in ['from=abc&until=86400', 'from=0&until=0',
                                'from=0', 'until=86400', 'year=2200',
                                'from=1&until=86400', 'from=86400&until=0',
                                'from=0&until=9999999999', 'year=2024&year=2025']:
                    status, _, raw = call(endpoint, 'GET', '/api/admin/usage',
                                          query=invalid, extra=admin_auth)
                    assert status == 400, (invalid, status, raw)
                other_workspace = root / 'runtime' / other / 'workspace'
                assert Path(other_session['workdir']).resolve() == other_workspace.resolve(), other_session
                assert other_workspace.resolve() != workspace.resolve()
                (workspace / 'same-name.txt').write_text('admin-only')
                (other_workspace / 'same-name.txt').write_text('other-only')
                other_files = f"/api/sessions/{other_session['id']}/files"
                admin_storage = storage_usage()
                with sqlite3.connect(database) as web_database:
                    web_database.execute(
                        "UPDATE fcgi_quota_profiles SET storage_bytes=16 WHERE name='free'")
                try:
                    for size, expected in [(17, 429), (16, 201)]:
                        status, _, raw = call(endpoint, 'POST', other_files, b'x' * size,
                            extra=dict(other_auth, CONTENT_TYPE='application/octet-stream'),
                            query='name=member-quota.txt')
                        assert status == expected, (status, raw)
                    status, _, raw = call(endpoint, 'GET', '/api/me/quota', extra=other_auth)
                    assert status == 200 and json.loads(raw)['storage']['used_bytes'] == 16, raw
                    assert storage_usage() == admin_storage
                finally:
                    with sqlite3.connect(database) as web_database:
                        web_database.execute(
                            "UPDATE fcgi_quota_profiles SET storage_bytes=1073741824 WHERE name='free'")
                query = 'root=workspace&path=same-name.txt'
                status, _, raw = call(endpoint, 'GET', files + '/content', query=query, extra=admin_auth)
                assert status == 200 and raw == 'admin-only', (status, raw)
                status, _, raw = call(endpoint, 'GET', other_files + '/content', query=query, extra=other_auth)
                assert status == 200 and raw == 'other-only', (status, raw)
                status, _, raw = call(endpoint, 'GET', files + '/content', query=query, extra=other_auth)
                assert status == 404, (status, raw)
                query = urllib.parse.urlencode({'path': str(workspace / 'same-name.txt')})
                status, _, raw = call(endpoint, 'GET', other_files + '/content', query=query, extra=other_auth)
                assert status == 404, (status, raw)
                status, _, raw = call(endpoint, 'POST', '/api/sessions',
                                      {'workdir': str(workspace)}, extra=other_auth)
                assert status == 403, (status, raw)
                # Current contract: conversations of one account share its root.
                status, _, raw = call(endpoint, 'POST', '/api/sessions', {}, extra=admin_auth)
                assert status == 201, (status, raw)
                assert Path(json.loads(raw)['workdir']).resolve() == workspace.resolve(), raw
                # Role checks apply to the API, independently of Web navigation.
                status, _, raw = call(endpoint, 'GET', '/api/me', extra=other_auth)
                assert status == 200 and json.loads(raw)['role'] == 'user', raw
                status, _, raw = call(endpoint, 'GET', '/api/admin/users', extra=other_auth)
                assert status == 403, (status, raw)
                status, _, raw = call(endpoint, 'POST', '/api/admin/invitations', {}, extra=other_auth)
                assert status == 403, (status, raw)
                status, _, raw = call(endpoint, 'PATCH', f'/api/admin/users/{user}',
                                      {'role': 'user'}, extra=admin_auth)
                assert status == 409 and json.loads(raw)['error'] == 'last_admin', (status, raw)
                status, _, raw = call(endpoint, 'PATCH', f'/api/admin/users/{other}',
                                      {'role': 'owner'}, extra=admin_auth)
                assert status == 400, (status, raw)
                status, _, raw = call(endpoint, 'PATCH', f'/api/admin/users/{other}',
                                      {'role': 'admin'}, extra=admin_auth)
                assert status == 204, (status, raw)
                status, _, raw = call(endpoint, 'GET', '/api/admin/users', extra=other_auth)
                assert status == 200 and 'password_hash' not in raw, (status, raw)
                status, _, raw = call(endpoint, 'GET', '/api/admin/usage', extra=other_auth)
                assert status == 200, (status, raw)
                status, _, raw = call(endpoint, 'PATCH', f'/api/admin/users/{other}',
                                      {'role': 'user'}, extra=admin_auth)
                assert status == 204, (status, raw)
                status, _, raw = call(endpoint, 'GET', '/api/admin/users', extra=other_auth)
                assert status == 403, (status, raw)
                status, _, raw = call(endpoint, 'PATCH', f'/api/admin/users/{other}',
                                      {'disabled': True}, extra=admin_auth)
                assert status == 204, (status, raw)
                status, _, raw = call(endpoint, 'GET', '/api/me', extra=other_auth)
                assert status == 401, (status, raw)
                status, _, raw = call(endpoint, 'PATCH', f'/api/admin/users/{other}',
                                      {'disabled': False}, extra=admin_auth)
                assert status == 204, (status, raw)
                status, _, raw = call(endpoint, 'GET', '/api/me', extra=other_auth)
                assert status == 401, (status, raw)
                other_auth = login('other-user', 'other-password')

                def invitation(settings):
                    status, _, raw = call(endpoint, 'POST', '/api/admin/invitations',
                                          settings, extra=admin_auth)
                    assert status == 201, (status, raw)
                    return json.loads(raw)['items'][0]

                status, _, raw = call(endpoint, 'POST', '/api/signup',
                                      {'username': 'missing-code', 'password': 'test-password'})
                assert status == 403, (status, raw)
                single = invitation({'count': 1, 'max_uses': 1, 'expires_at': None, 'label': 'single use'})
                with ThreadPoolExecutor(max_workers=6) as executor:
                    results = list(executor.map(lambda index: call(
                        endpoint, 'POST', '/api/signup',
                        {'username': f'invited-{index}', 'password': 'test-password',
                         'role': 'admin', 'invitation_code': single['code']}), range(6)))
                assert sum(status == 201 for status, _, _ in results) == 1, results
                assert all(status in (201, 403) for status, _, _ in results), results
                assert all(json.loads(raw)['role'] == 'user' for status, _, raw in results if status == 201)
                status, _, raw = call(endpoint, 'GET',
                    f"/api/admin/invitations/{single['id']}/uses", extra=admin_auth)
                assert status == 200 and len(json.loads(raw)['items']) == 1, (status, raw)
                status, _, raw = call(endpoint, 'GET', '/api/admin/invitations', extra=admin_auth)
                assert status == 200 and single['code'] not in raw and 'code_hash' not in raw, raw
                retry = invitation({'expires_at': None})
                status, _, raw = call(endpoint, 'POST', '/api/signup',
                                      {'username': 'other-user', 'password': 'test-password',
                                       'invitation_code': retry['code']})
                assert status == 409, (status, raw)
                status, _, raw = call(endpoint, 'PATCH', f"/api/admin/invitations/{retry['id']}",
                                      {'enabled': False}, extra=admin_auth)
                assert status == 204, (status, raw)
                status, _, raw = call(endpoint, 'POST', '/api/signup',
                                      {'username': 'retry-user', 'password': 'test-password',
                                       'invitation_code': retry['code']})
                assert status == 403, (status, raw)
                status, _, raw = call(endpoint, 'PATCH', f"/api/admin/invitations/{retry['id']}",
                                      {'enabled': True}, extra=admin_auth)
                assert status == 204, (status, raw)
                status, _, raw = call(endpoint, 'POST', '/api/signup',
                                      {'username': 'retry-user', 'password': 'test-password',
                                       'invitation_code': retry['code']})
                assert status == 201, (status, raw)
                expiry = int(time.time()) + 1
                expired = invitation({'expires_at': expiry})
                time.sleep(max(0, expiry - time.time()) + .05)
                status, _, raw = call(endpoint, 'POST', '/api/signup',
                                      {'username': 'expired-code', 'password': 'test-password',
                                       'invitation_code': expired['code']})
                assert status == 403, (status, raw)

                # Credentials, roles and invitation redemption survive restart.
                storage_before_restart = storage_usage()
                process.terminate()
                process.wait(timeout=8)
                process = subprocess.Popen([str(binary)], env=env, stdout=log, stderr=log)
                deadline = time.monotonic() + 10
                while time.monotonic() < deadline:
                    try:
                        status, _, raw = call(endpoint, 'GET', '/api/admin/invitations', extra=admin_auth)
                        if status == 200:
                            break
                    except (OSError, AssertionError):
                        pass
                    assert process.poll() is None, (root / 'stderr.log').read_text()
                    time.sleep(.05)
                else:
                    raise AssertionError('admin state unavailable after restart')
                assert storage_usage() == storage_before_restart
                restored = {item['id']: item for item in json.loads(raw)['items']}
                assert restored[single['id']]['status'] == 'used', restored
                assert restored[single['id']]['uses'] == 1, restored
                assert restored[expired['id']]['status'] == 'expired', restored
                status, _, raw = call(endpoint, 'GET', '/api/admin/users', extra=other_auth)
                assert status == 403, (status, raw)
                status, _, raw = call(endpoint, 'GET', messages_path, extra=admin_auth)
                assert status == 200, (status, raw)
                restored = next(item for item in json.loads(raw)['items']
                                if item.get('feedback_id') == response_id)
                assert restored['feedback_rating'] == 'up', restored
                with sqlite3.connect(database) as web_database:
                    saved = web_database.execute(
                        'SELECT user_id,session_id,response_id,message_sequence,turn_id,rating '
                        'FROM fcgi_response_feedback').fetchall()
                assert saved == [(user, session, response_id, answer['sequence_no'], answer['turn_id'], 'up')], saved
                public_auth = {'HTTP_AUTHORIZATION': 'Share ' + shared_id}
                status, _, raw = call(endpoint, 'GET', '/api/public/share', extra=public_auth)
                assert status == 200, (status, raw)
                status, _, raw = call(endpoint, 'DELETE', f'/api/sessions/{session}', extra=admin_auth)
                assert status == 204, (status, raw)
                assert storage_usage() == storage_before_restart - share_storage_bytes
                status, _, raw = call(endpoint, 'GET', '/api/public/share', extra=public_auth)
                assert status == 404, (status, raw)
                with sqlite3.connect(database) as web_database:
                    assert web_database.execute('SELECT count(*) FROM fcgi_response_feedback').fetchone()[0] == 0
                verify_canvas_clipboard(call, endpoint, workspace, admin_auth, other_auth)
                verify_input_resources(call, endpoint, workspace, admin_auth, other_auth, user, other)
                verify_media_info(call, endpoint, workspace, admin_auth, other_auth)
                print('PASS: persistent response ratings, cancellation, ownership, stale IDs, restart and deletion')
                print('PASS: administrator roles, disablement, invitation lifecycle, concurrency and restart')
                print('PASS: two real logins have distinct workspaces and cannot cross file endpoints')
                print('PASS: file protocol, previews, Unicode, pagination, authentication and traversal isolation')
                print('PASS: pagination, history, update, escaping, limits and multiple default chats')
    finally:
        if process is not None:
            process.terminate()
            try:
                process.wait(timeout=8)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
        model.shutdown()


if __name__ == '__main__':
    main()
