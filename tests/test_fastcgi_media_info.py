"""Probe real media headers through the authenticated managed-file boundary."""
import json
import shutil
import subprocess
import struct
import urllib.parse


def verify_media_info(call, endpoint, workspace, owner_auth, other_auth):
    ffmpeg = shutil.which('ffmpeg')
    assert ffmpeg and shutil.which('ffprobe'), 'Media details require ffmpeg/ffprobe fixtures'
    status, _, raw = call(endpoint, 'POST', '/api/sessions',
                          {'name': 'Media details acceptance'}, extra=owner_auth)
    assert status == 201, (status, raw)
    session = json.loads(raw)['id']
    files = f'/api/sessions/{session}/files'
    source = workspace / 'media-info-source.mp4'
    rotated = workspace / 'media-info-rotated.mov'
    silent = workspace / 'media-info-silent.mp4'
    anamorphic = workspace / 'media-info-anamorphic.mp4'
    image = workspace / 'media-info-image.png'
    oriented = workspace / 'media-info-oriented.jpg'
    covered = workspace / 'media-info-covered.mp4'
    corrupt = workspace / 'media-info-corrupt.mp4'
    text = workspace / 'media-info-text.txt'
    wav = workspace / 'media-info-audio.wav'
    mp3 = workspace / 'media-info-audio.mp3'
    flac = workspace / 'media-info-audio.flac'
    m4a = workspace / 'media-info-audio.m4a'
    opus = workspace / 'media-info-audio.opus'
    cover_audio = workspace / 'media-info-cover-audio.mp3'
    fake_audio = workspace / 'media-info-fake-audio.mp3'
    audio_files = [wav, mp3, flac, m4a, opus, cover_audio, fake_audio]

    def run(arguments):
        subprocess.run([ffmpeg, '-v', 'error', '-y', *arguments],
                       check=True, capture_output=True, timeout=10)

    def probe(path, auth=owner_auth, **options):
        query = urllib.parse.urlencode({'root': 'workspace', 'path': path.name, **options})
        return call(endpoint, 'GET', files + '/media', query=query, extra=auth)

    try:
        run(['-f', 'lavfi', '-i', 'color=red:size=160x90:rate=30000/1001:duration=1.1',
             '-f', 'lavfi', '-i', 'sine=frequency=440:duration=1.1',
             '-c:v', 'libx264', '-pix_fmt', 'yuv420p', '-c:a', 'aac', str(source)])
        run(['-display_rotation:v:0', '90', '-i', str(source), '-c', 'copy', str(rotated)])
        run(['-i', str(source), '-an', '-c:v', 'copy', str(silent)])
        run(['-i', str(source), '-an', '-vf', 'setsar=2', '-c:v', 'libx264', str(anamorphic)])
        run(['-f', 'lavfi', '-i', 'color=blue:size=160x90', '-frames:v', '1', str(image)])
        run(['-f', 'lavfi', '-i', 'color=blue:size=160x90', '-frames:v', '1', str(oriented)])
        def thumbnail(path, edge=128, auth=owner_auth):
            query = urllib.parse.urlencode({'path': path.name, 'thumbnail': edge})
            return call(endpoint, 'GET', files + '/content', query=query,
                        extra=auth, binary=True)

        status, headers, body = thumbnail(image)
        assert status == 200 and headers['content-type'] == 'image/webp', (status, body[:100])
        assert body[:4] == b'RIFF' and body[8:12] == b'WEBP'
        assert struct.unpack_from('<HH', body, 26) == (128, 72)
        tag = headers['etag']
        conditional = dict(owner_auth, HTTP_IF_NONE_MATCH=tag)
        status, _, cached = thumbnail(image, auth=conditional)
        assert status == 304 and not cached
        assert thumbnail(image, auth=other_auth)[0] in (403, 404)
        assert thumbnail(image, 0)[0] == thumbnail(image, 129)[0] == 400
        for edge in (256, 512, 1024):
            status, headers, _ = thumbnail(image, edge)
            assert status == 200 and headers['etag'] != tag

        text.write_bytes(image.read_bytes())
        assert thumbnail(text, auth=conditional)[0] == 304
        text.write_bytes(oriented.read_bytes())
        status, headers, _ = thumbnail(text, auth=conditional)
        assert status == 200 and headers['etag'] != tag
        text.write_text('Invalid image')
        assert thumbnail(text)[0] == 422
        encoded = oriented.read_bytes()
        exif = (b'Exif\0\0II' + struct.pack('<HIH', 42, 8, 1) +
                struct.pack('<HHI', 0x112, 3, 1) + struct.pack('<H', 6) + b'\0' * 6)
        oriented.write_bytes(encoded[:2] + b'\xff\xe1' +
                            struct.pack('>H', len(exif) + 2) + exif + encoded[2:])
        run(['-i', str(image), '-i', str(source), '-map', '0:v', '-map', '1',
             '-c', 'copy', '-disposition:v:0', 'attached_pic', str(covered)])
        run(['-f', 'lavfi', '-i', 'sine=frequency=440:duration=1.1',
             '-ar', '48000', '-ac', '2', '-c:a', 'pcm_s16le', str(wav)])
        run(['-i', str(wav), '-ac', '1', '-ar', '44100', '-c:a', 'libmp3lame',
             '-b:a', '128k', str(mp3)])
        run(['-i', str(wav), '-c:a', 'flac', str(flac)])
        run(['-i', str(wav), '-ar', '44100', '-c:a', 'aac', str(m4a)])
        run(['-i', str(wav), '-ac', '1', '-c:a', 'libopus', str(opus)])
        run(['-i', str(mp3), '-i', str(image), '-map', '0:a', '-map', '1:v',
             '-c:a', 'copy', '-c:v', 'png', '-disposition:v:0', 'attached_pic', str(cover_audio)])
        fake_audio.write_bytes(image.read_bytes())
        corrupt.write_text('Not a video')
        text.write_text('Not media')
        status, _, raw = probe(source)
        info = json.loads(raw)
        assert status == 200 and (info['width'], info['height']) == (160, 90), (status, raw)
        assert info['aspect_width'] / info['aspect_height'] == 16 / 9, info
        assert abs(info['frame_rate'] - 30000 / 1001) < .00001, info
        assert 1 <= info['duration_seconds'] < 1.3, info
        assert info['has_audio'] is True and info['audio_codec'] == 'aac', info
        assert info['video_codec'] == 'h264' and info['version'], info
        status, _, raw = probe(source, version=info['version'])
        assert status == 200, (status, raw)
        status, _, raw = probe(source, version='stale')
        assert status == 409, (status, raw)
        status, _, raw = probe(rotated)
        info = json.loads(raw)
        assert status == 200 and (info['width'], info['height']) == (90, 160), (status, raw)
        assert info['aspect_width'] / info['aspect_height'] == 9 / 16, info
        status, _, raw = probe(silent)
        assert status == 200 and json.loads(raw)['has_audio'] is False, (status, raw)
        status, _, raw = probe(anamorphic)
        assert status == 200 and json.loads(raw)['aspect_width'] / json.loads(raw)['aspect_height'] == 32 / 9, (status, raw)
        status, _, raw = probe(image)
        info = json.loads(raw)
        assert status == 200 and (info['width'], info['height']) == (160, 90), (status, raw)
        assert 'frame_rate' not in info and 'has_audio' not in info, info
        status, _, raw = probe(oriented)
        info = json.loads(raw)
        assert status == 200 and (info['width'], info['height']) == (90, 160), (status, raw)
        status, _, raw = probe(covered)
        info = json.loads(raw)
        assert status == 200 and abs(info['frame_rate'] - 30000 / 1001) < .00001, (status, raw)
        for path, codec, rate, channels in [(wav, 'pcm_s16le', 48000, 2),
                (mp3, 'mp3', 44100, 1), (flac, 'flac', 48000, 2),
                (m4a, 'aac', 44100, 2), (opus, 'opus', 48000, 1),
                (cover_audio, 'mp3', 44100, 1)]:
            status, _, raw = probe(path)
            info = json.loads(raw)
            assert status == 200 and info['has_audio'] is True, (status, raw)
            assert info['audio_codec'] == codec and info['audio_sample_rate'] == rate, info
            assert info['audio_channels'] == channels, info
            assert 1 <= info['duration_seconds'] < 1.3, info
            assert 'width' not in info and 'height' not in info and 'frame_rate' not in info, info
            if path == wav:
                assert info['audio_bit_depth'] == 16 and info['audio_bit_rate'] == 1536000, info
            if path == mp3:
                assert info['audio_bit_rate'] == 128000, info
                status, _, raw = probe(path, version=info['version'])
                assert status == 200, (status, raw)
                status, _, raw = probe(path, version='stale')
                assert status == 409, (status, raw)
                status, _, raw = probe(path, other_auth)
                assert status in (403, 404), (status, raw)
        for path in [corrupt, text, fake_audio]:
            status, _, raw = probe(path)
            assert status == 400, (status, raw)
        status, _, raw = probe(source, other_auth)
        assert status in (403, 404), (status, raw)
        status, _, raw = call(endpoint, 'GET', files + '/media',
            query=urllib.parse.urlencode({'root': 'workspace', 'path': '../secret.mp4'}), extra=owner_auth)
        assert status in (403, 404), (status, raw)
        status, _, raw = call(endpoint, 'GET', files + '/media',
            query=urllib.parse.urlencode({'root': 'workspace', 'path': source.name}))
        assert status == 401, (status, raw)
    finally:
        for path in [source, rotated, silent, anamorphic, image, oriented, covered, corrupt, text, *audio_files]:
            path.unlink(missing_ok=True)
        status, _, raw = call(endpoint, 'DELETE', f'/api/sessions/{session}', extra=owner_auth)
        assert status == 204, (status, raw)
    print('PASS: real image/video/audio headers, rotation/SAR, fractional FPS, duration, audio codec/rate/channels/depth/bitrate, cover isolation, versions and access confinement')
