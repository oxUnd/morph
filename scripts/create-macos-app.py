#!/usr/bin/env python3
"""Create a local terminal launcher with Homebrew onboarding."""

import argparse
import hashlib
import os
from pathlib import Path
import plistlib
import re
import shutil
import subprocess
import sys


def choose_signing_identity(listing):
    identities = re.findall(r'^\s*\d+\) ([0-9A-Fa-f]{40}) "([^"]+)"', listing, re.MULTILINE)
    for prefix in ("Developer ID Application:", "Apple Development:"):
        matches = [fingerprint for fingerprint, name in identities if name.startswith(prefix)]
        if len(matches) == 1:
            return matches[0]
        if len(matches) > 1:
            raise ValueError("Multiple signing identities found; choose one with --sign-identity.")
    raise ValueError("No stable signing identity found. Use --sign-identity with a certificate, "
                     "or explicitly use --sign-identity - for an ad-hoc test build.")


def launch_script():
    return """#!/bin/sh
set +x
set +v
exec "$(/usr/bin/dirname "$0")/../MacOS/Morph" --run "$@"
"""

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    if sys.version_info < (3, 11):
        parser.error("Creating the launcher requires Python 3.11 or newer.")
    parser.add_argument("--binary", type=Path)
    parser.add_argument("--formula", default="oxund/morph/morph", help="Homebrew formula used to install Morph")
    parser.add_argument("--output", type=Path, default=Path("build/Morph.app"))
    parser.add_argument("--sign-identity", help="Stable codesigning identity; '-' explicitly selects ad-hoc signing")
    args = parser.parse_args()
    if sys.platform != "darwin":
        parser.error("This launcher requires macOS.")
    binary = args.binary.expanduser().resolve(strict=True) if args.binary else None
    if binary and (not binary.is_file() or not os.access(binary, os.X_OK)):
        parser.error("--binary must name a Morph executable")
    icon = Path(__file__).resolve().parent.parent / "misc/macos/Morph.icns"
    if not icon.is_file():
        parser.error(f"Missing app icon: {icon}")
    output = args.output.expanduser().absolute()
    if output.suffix != ".app":
        parser.error("--output must end in .app")
    if output.exists():
        parser.error(f"Output already exists: {output}; remove it before rebuilding")
    identity = args.sign_identity
    if identity is None:
        listing = subprocess.run(["/usr/bin/security", "find-identity", "-v", "-p", "codesigning"],
                                 capture_output=True, text=True, check=True).stdout
        try:
            identity = choose_signing_identity(listing)
        except ValueError as error:
            parser.error(str(error))
    output.parent.mkdir(parents=True, exist_ok=True)
    resources = output / "Contents/Resources"
    executable = output / "Contents/MacOS/Morph"
    resources.mkdir(parents=True)
    executable.parent.mkdir(parents=True)
    source = Path(__file__).with_name("macos-launcher.swift")
    credentials = Path(__file__).with_name("macos-credentials.swift")
    handoff = Path(__file__).with_name("macos-handoff.swift")
    subprocess.run(["/usr/bin/xcrun", "swiftc", "-O", "-framework", "AppKit",
                    "-framework", "Security", str(source), str(credentials), str(handoff),
                    str(Path(__file__).with_name("macos-web-service.swift")),
                    str(Path(__file__).with_name("macos-updates.swift")),
                    str(Path(__file__).with_name("macos-config-editor.swift")),
                    str(Path(__file__).with_name("macos-shell-environment.swift")),
                    "-o", str(executable)], check=True)
    shutil.copy2(Path(__file__).with_name("morph_config_env.py"),
                 resources / "morph_config_env.py")
    shutil.copy2(Path(__file__).with_name("macos-kitty.conf"),
                 resources / "macos-kitty.conf")
    shutil.copy2(Path(__file__).resolve().parent.parent / "misc/macos/starter-config.toml",
                 resources / "starter-config.toml")
    launcher = output / "Contents/Resources/launch-morph.sh"
    launcher.write_text(launch_script())
    launcher.chmod(0o700)
    icon_name = "Morph-" + hashlib.sha256(icon.read_bytes()).hexdigest()[:12]
    shutil.copy2(icon, output / f"Contents/Resources/{icon_name}.icns")
    plist_path = output / "Contents/Info.plist"
    info = dict(CFBundleIdentifier="com.morph.terminal-launcher",
                CFBundleName="Morph", CFBundleDisplayName="Morph",
                CFBundleExecutable="Morph", CFBundlePackageType="APPL",
                CFBundleVersion="7", CFBundleShortVersionString="2.4",
                MorphExecutable=str(binary) if binary else "",
                MorphHomebrewFormula=args.formula,
                MorphPythonExecutable=sys.executable,
                MorphSigningIdentity=identity,
                NSHighResolutionCapable=True,
                NSAppleEventsUsageDescription="Morph opens your selected terminal.",
                CFBundleIconFile=f"{icon_name}.icns", CFBundleIconName=icon_name)
    with plist_path.open("wb") as stream:
        plistlib.dump(info, stream)
    subprocess.run(["/usr/bin/codesign", "--force", "--timestamp=none", "--sign", identity, str(output)],
                   check=True)
    print(f"Created {output} (launches {binary})")


if __name__ == "__main__":
    main()
