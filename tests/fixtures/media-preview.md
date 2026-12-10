`media-preview.heic` is a generated 96 × 64 solid red HEIC image (410 bytes).
It is a small browser HEIF/HEVC decoding fixture, without downloads or an
encoder at preview time. It contains no user data. Upload it into the file
manager and check that both its thumbnail and full preview are solid red.

Created with FFmpeg and libheif's encoder:

```sh
ffmpeg -f lavfi -i color=c=red:s=96x64 -frames:v 1 red.png
heif-enc -q 50 red.png -o media-preview.heic
```

The same red image can be embedded as MP3/MP4 artwork for browser cover checks;
use a blue video frame to distinguish embedded artwork from frame fallback.
