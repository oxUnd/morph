"""Run in the installed package with .venv/bin/python -B test_depth.py."""

from fractions import Fraction
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

from main import handle

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT / "models"))


class TestDepth(unittest.TestCase):
    def test_invalid(self):
        with tempfile.TemporaryDirectory() as root:
            base = {"jsonrpc": "2.0", "id": 7, "method": "run",
                    "context": {"output_dir": root}}
            video = str(Path(root) / "source.mp4")
            Path(video).touch()
            for item in ({}, {"duration": 0}, {"start_time": -1}, {"duration": False},
                         {"resolution": "1080p"}, {"extra": 1}, {"video": "relative.mp4"}):
                args = {"video": video, **item} if item else {}
                reply = handle(io.StringIO(json.dumps({**base, "params": args})))
                self.assertEqual(reply["id"], 7)
                self.assertEqual(reply["error"]["code"], -32602)
            self.assertEqual(len(list(Path(root).iterdir())), 1)

    def test_time_range_and_window_join(self):
        import av
        import numpy as np
        import inference

        class Fake:
            def infer_video_depth(self, inputs, rate, **kwargs):
                # Deliberately change the depth axis between chunks.
                values = inputs[:, :, :, 0].astype(np.float32)
                if len(inputs) < 88:
                    values = values * 2 + 3
                return values, rate

        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)
            src = path / "portrait.mp4"
            with av.open(str(src), "w") as out:
                stream = out.add_stream("libx264", rate=24)
                stream.codec_context.width, stream.codec_context.height = 72, 128
                for i in range(120):
                    values = np.tile(np.arange(72, dtype=np.uint8), (128, 1)) + i
                    out.mux(stream.encode(av.VideoFrame.from_ndarray(values, format="gray")))
                out.mux(stream.encode())

            with patch.object(inference, "load", return_value=(Fake(), "cpu")):
                info = inference.extract(src, path, 0.5, 4, "480p", "cpu")
                with self.assertRaises(ValueError):
                    inference.extract(src, path, 60, 1, "720p", "cpu")
            self.assertEqual((info["width"], info["height"]), (480, 854))
            with av.open(info["path"]) as output:
                self.assertFalse(output.streams.audio)
                frames = list(output.decode(video=0))
                self.assertEqual(len(frames), 96)
                for index, frame in enumerate(frames):
                    self.assertEqual(frame.pts * frame.time_base, Fraction(index, 24))
                gray = np.array([f.to_ndarray(format="gray").mean() for f in frames])
                self.assertGreater(gray[-1] - gray[0], 100)
                self.assertLess(abs(np.diff(gray)).max(), 8)


if __name__ == "__main__":
    unittest.main()
