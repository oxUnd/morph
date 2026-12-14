"""Install only inference sources from a pinned Video Depth Anything commit."""

import hashlib
from pathlib import Path
from subprocess import run
import tempfile
import zipfile


REVISION = "4f5ae23172ba60fd7bc11ef671cca678842c7072"
SOURCES = f"https://codeload.github.com/DepthAnything/Video-Depth-Anything/zip/{REVISION}"
SOURCE_HASH = "012dc88e5feb7e51f5794f9b8013f4c786aa3d61c60b8e0c3c5a45e1e0feb7c5"
WEIGHTS = ("https://huggingface.co/depth-anything/Video-Depth-Anything-Small/"
           "resolve/main/video_depth_anything_vits.pth?download=true")
WEIGHT_HASH = "13379300b739e659f076a59d52e9801bd8d38c541a7e71f73bbca4dcfb013609"


def verified(path, digest):
    if not path.exists():
        return False
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest() == digest


def download(url, dest, digest):
    if verified(dest, digest):
        return
    with tempfile.TemporaryDirectory(dir=dest.parent) as tmp:
        path = Path(tmp) / "download"
        run(["curl", "--proto", "=https", "-fsSL", "--retry", "3", "--max-time", "900",
             "-o", path, url], check=True)
        if not verified(path, digest):
            raise RuntimeError(f"Checksum mismatch for {dest}")
        path.replace(dest)


if __name__ == "__main__":
    dest = Path(__file__).resolve().parent / "models"
    dest.mkdir(exist_ok=True)
    archive = dest / "inference.zip"
    download(SOURCES, archive, SOURCE_HASH)
    with zipfile.ZipFile(archive) as code:
        for member in code.namelist():
            relative = member.removeprefix(f"Video-Depth-Anything-{REVISION}/")
            if relative == "LICENSE" or (relative.endswith(".py") and
                                         relative.startswith(("video_depth_anything/", "utils/"))):
                path = dest / relative
                path.parent.mkdir(parents=True, exist_ok=True)
                data = code.read(member)
                # Keep one FFmpeg implementation (PyAV). The OpenCV wheels also
                # load FFmpeg and duplicate Objective-C classes on macOS.
                if b"import cv2" in data:
                    data = data.replace(b"import cv2", b"# Morph: use PyTorch for resizing.\n"
                                        b"import depth_resize as cv2")
                path.write_bytes(data)
    download(WEIGHTS, dest / "small.pth", WEIGHT_HASH)
