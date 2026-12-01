#!/usr/bin/env python3
"""Create a local terminal launcher for an existing Morph executable."""

import argparse
import hashlib
import os
from pathlib import Path
import plistlib
import shlex
import shutil
import subprocess
import sys


def launch_script(binary):
    return """#!/bin/bash
set +x
set +v
load_key() {
    local name="$1" env_name="$2" value
    if value="$(/usr/bin/security find-generic-password \\
        -a "${USER:-$(/usr/bin/id -un)}" -s "morphctl.$name" -w 2>/dev/null)"; then
        export "$env_name=$value"
    fi
}
load_key deepseek DEEPSEEK_API_KEY
load_key volcengine VOLCENGINE_API_KEY
load_key mimo MIMO_API_KEY
exec """ + shlex.quote(str(binary)) + " \"$@\"\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--output", type=Path, default=Path("build/Morph.app"))
    args = parser.parse_args()
    if sys.platform != "darwin":
        parser.error("This launcher requires macOS.")
    binary = args.binary.expanduser().resolve(strict=True)
    if not binary.is_file() or not os.access(binary, os.X_OK):
        parser.error("--binary must name a Morph executable")
    icon = Path(__file__).resolve().parent.parent / "misc/macos/Morph.icns"
    if not icon.is_file():
        parser.error(f"Missing app icon: {icon}")
    output = args.output.expanduser().absolute()
    if output.suffix != ".app":
        parser.error("--output must end in .app")
    if output.exists():
        parser.error(f"Output already exists: {output}; remove it before rebuilding")
    output.parent.mkdir(parents=True, exist_ok=True)
    resources = output / "Contents/Resources"
    executable = output / "Contents/MacOS/Morph"
    resources.mkdir(parents=True)
    executable.parent.mkdir(parents=True)
    source = Path(__file__).with_name("macos-launcher.swift")
    subprocess.run(["/usr/bin/xcrun", "swiftc", "-O", "-framework", "AppKit",
                    str(source), "-o", str(executable)], check=True)
    shutil.copy2(Path(__file__).with_name("macos-kitty.conf"),
                 resources / "macos-kitty.conf")
    launcher = output / "Contents/Resources/launch-morph.sh"
    launcher.write_text(launch_script(binary))
    launcher.chmod(0o700)
    icon_name = "Morph-" + hashlib.sha256(icon.read_bytes()).hexdigest()[:12]
    shutil.copy2(icon, output / f"Contents/Resources/{icon_name}.icns")
    plist_path = output / "Contents/Info.plist"
    info = dict(CFBundleIdentifier="com.morph.terminal-launcher",
                CFBundleName="Morph", CFBundleDisplayName="Morph",
                CFBundleExecutable="Morph", CFBundlePackageType="APPL",
                CFBundleVersion="1", CFBundleShortVersionString="1.0",
                NSHighResolutionCapable=True,
                NSAppleEventsUsageDescription="Morph opens your selected terminal.",
                CFBundleIconFile=f"{icon_name}.icns", CFBundleIconName=icon_name)
    with plist_path.open("wb") as stream:
        plistlib.dump(info, stream)
    subprocess.run(["/usr/bin/codesign", "--force", "--sign", "-", str(output)],
                   check=True)
    print(f"Created {output} (launches {binary})")


if __name__ == "__main__":
    main()
