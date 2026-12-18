#!/usr/bin/env python3
"""Launcher regressions using temporary configs and a fake credential store."""
import io
import json
import socket
from pathlib import Path
import plistlib
import shutil
import runpy
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
INSPECTOR = ROOT / "scripts/morph_config_env.py"
inspector = runpy.run_path(str(INSPECTOR))
inspect_config = inspector["inspect_config"]
ports = runpy.run_path(str(ROOT / "scripts/morph_web_ports.py"))
choose_signing_identity = runpy.run_path(str(ROOT / "scripts/create-macos-app.py"))["choose_signing_identity"]


class ConfigTests(unittest.TestCase):
    def test_starter_template(self):
        import tomllib
        template = ROOT / "misc/macos/starter-config.toml"
        data = tomllib.loads(template.read_text())
        self.assertEqual(set(data["model"]), {"text", "vision", "image", "video"})
        self.assertNotIn("api_key", data["model"]["text"])
        self.assertEqual(inspect_config(template)["names"], ["DEEPSEEK_API_KEY", "VOLCENGINE_API_KEY"])

    def setUp(self):
        self.folder = tempfile.TemporaryDirectory(prefix="morph-config-test-")
        self.addCleanup(self.folder.cleanup)
        self.config = Path(self.folder.name) / "selected config's.toml"

    def test_nested_quoted_multiline_deduplicated_names(self):
        self.config.write_text('''# api_key_env = "COMMENT_KEY"
[model.text]
"api_key_env" = "SHARED_KEY"
api_key = "literal-placeholder"
[model.image]
api_key_env = 'SHARED_KEY'
[model.vision]
api_key_env = """VISION_KEY"""
[[custom]]
provider = { api_key_env = "OTHER_KEY" }
[[custom]]
api_key_env = ""
''')
        result = inspect_config(self.config)
        self.assertEqual(result["names"], ["OTHER_KEY", "SHARED_KEY", "VISION_KEY"])
        self.assertNotIn("literal-placeholder", json.dumps(result))
        fingerprint = result["fingerprint"]
        with self.config.open("a") as stream:
            stream.write("\n# edited\n")
        self.assertNotEqual(inspect_config(self.config)["fingerprint"], fingerprint)

    def test_no_required_environment(self):
        self.config.write_text('[model.text]\napi_key = "literal-placeholder"\n')
        self.assertEqual(inspect_config(self.config)["names"], [])

    def test_invalid_and_malformed_configs_do_not_echo_secrets(self):
        for text in ('api_key_env = 1', 'api_key_env = "BAD;NAME"',
                     'api_key = "sensitive-placeholder"\nbroken = "'):
            with self.subTest(text=text):
                self.config.write_text(text)
                result = subprocess.run([sys.executable, str(INSPECTOR), str(self.config)],
                                        text=True, capture_output=True, check=False)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("error", json.loads(result.stdout))
                self.assertNotIn("sensitive-placeholder", result.stdout + result.stderr)
                self.assertEqual(result.stderr, "")


    def test_web_handoff_is_bound_to_web_config(self):
        def payload(values, fingerprint=""):
            return io.BytesIO(json.dumps(dict(fingerprint=fingerprint, values=values)).encode())

        read = inspector["web_credentials"]
        first = {"OPENAI_API_KEY": "first"}
        self.assertEqual(read(self.config, payload(first)), first)
        self.config.write_text('api_key_env = "WEB_KEY"')
        digest = inspect_config(self.config)["fingerprint"]
        values = {"WEB_KEY": "web-placeholder"}
        self.assertEqual(read(self.config, payload(values, digest)), values)
        for packet in (payload(first, digest), payload(values), payload({"WEB_KEY": " "}, digest),
                       io.BytesIO(b"{" + b"x" * 65536), payload({"WEB_KEY": 1}, digest)):
            with self.assertRaises(ValueError):
                read(self.config, packet)


class ListenerTests(unittest.TestCase):
    def test_conflicts_duplicates_and_reserved_preferences(self):
        with socket.socket() as busy, socket.socket() as available:
            busy.bind(("127.0.0.1", 0))
            busy.listen()
            available.bind(("127.0.0.1", 0))
            free = available.getsockname()[1]
            available.close()
            port = busy.getsockname()[1]
            result = ports["select_ports"]({"port": port, "relay": free, "fastcgi": free})
            self.assertEqual(result["relay"], free)
            self.assertNotIn(port, result.values())
            self.assertEqual(len(set(result.values())), 3)
            self.assertTrue(38271 <= result["port"] <= 38280)
            self.assertTrue(38291 <= result["fastcgi"] <= 38300)
            for invalid in (0, -1, 65536, True):
                with self.assertRaises(ValueError):
                    ports["select_ports"]({"port": invalid})

    def test_retry_only_on_lost_listener(self):
        attempts = []
        with socket.socket() as raced:
            def launch(selected):
                attempts.append(selected)
                if len(attempts) == 1:
                    raced.bind(("127.0.0.1", selected["port"]))
                    raced.listen()
                    raise RuntimeError("bind failed")
                raise RuntimeError("bad config")

            with self.assertRaisesRegex(RuntimeError, "bad config"):
                ports["start_on_free_ports"]({"port": 38271, "relay": 38281}, launch)
        self.assertEqual(len(attempts), 2)
        self.assertNotEqual(attempts[0]["port"], attempts[1]["port"])
        self.assertEqual(attempts[0]["relay"], attempts[1]["relay"])


class SigningTests(unittest.TestCase):
    def test_stable_identity_selection_and_no_silent_adhoc_fallback(self):
        development = "A" * 40
        distribution = "B" * 40
        self.assertEqual(choose_signing_identity(
            f'1) {development} "Apple Development: Test"\n'
            f'2) {distribution} "Developer ID Application: Test"'), distribution)
        self.assertEqual(choose_signing_identity(
            f'1) {development} "Apple Development: Test"'), development)
        with self.assertRaises(ValueError):
            choose_signing_identity("0 valid identities found")
        with self.assertRaises(ValueError):
            choose_signing_identity(f'1) {development} "Developer ID Application: First"\n'
                                    f'2) {distribution} "Developer ID Application: Second"')


class NativeLauncherTests(unittest.TestCase):
    def test_single_window_onboarding(self):
        with tempfile.TemporaryDirectory(prefix="morph-onboarding-test-") as directory:
            bundle = Path(directory) / "OnboardingTests.app/Contents"
            binary = bundle / "MacOS/onboarding-tests"
            binary.parent.mkdir(parents=True)
            resources = bundle / "Resources"
            resources.mkdir()
            with (bundle / "Info.plist").open("wb") as stream:
                plistlib.dump({"CFBundleExecutable": binary.name,
                               "CFBundleIdentifier": "com.morph.onboarding-tests",
                               "CFBundlePackageType": "APPL"}, stream)
            shutil.copy2(INSPECTOR, resources / INSPECTOR.name)
            shutil.copy2(ROOT / "scripts/macos-kitty.conf", resources / "macos-kitty.conf")
            (resources / "launch-morph.sh").write_text("#!/bin/sh\nexit 1\n")
            subprocess.run(["/usr/bin/xcrun", "swiftc", "-warnings-as-errors",
                            "-D", "MORPH_LAUNCHER_TEST", "-framework", "AppKit",
                            "-framework", "Security", str(ROOT / "scripts/macos-launcher.swift"),
                            str(ROOT / "scripts/macos-credentials.swift"),
                            str(ROOT / "scripts/macos-handoff.swift"),
                            str(ROOT / "scripts/macos-web-service.swift"),
                            str(ROOT / "scripts/macos-updates.swift"),
                            str(ROOT / "scripts/macos-config-editor.swift"),
                            str(ROOT / "scripts/macos-shell-environment.swift"),
                            str(Path(__file__).with_name("test_macos_onboarding.swift")),
                            "-o", str(binary)], check=True)
            subprocess.run(["/usr/bin/codesign", "--force", "--sign", "-", str(bundle.parent)], check=True)
            subprocess.run([str(binary)], check=True, timeout=25)

    def test_fake_keychain_and_packaged_run_mode(self):
        with tempfile.TemporaryDirectory(prefix="morph-native-test-") as directory:
            root = Path(directory)
            tests = root / "credential-tests"
            subprocess.run(["/usr/bin/xcrun", "swiftc", "-warnings-as-errors", "-framework", "Security", "-framework", "AppKit",
                            str(ROOT / "scripts/macos-credentials.swift"),
                            str(ROOT / "scripts/macos-handoff.swift"),
                            str(ROOT / "scripts/macos-config-editor.swift"),
                            str(ROOT / "scripts/macos-shell-environment.swift"),
                            str(Path(__file__).with_name("test_macos_credentials.swift")), "-o", str(tests)], check=True)
            subprocess.run([str(tests)], check=True)
            binary = root / "fake morph's binary"
            binary.write_text('''#!/bin/bash
[ "$1" = -c ] && [ "$3" = -w ] && [ "$4" = "workspace with spaces" ] || exit 9
[ "$DEEPSEEK_API_KEY" = fake-deepseek-placeholder ] || exit 10
[ "$VOLCENGINE_API_KEY" = fake-volcengine-placeholder ] || exit 11
[ "$PATH" = /frozen/custom/bin:/usr/bin:/bin ] || exit 12
[ "$MORPH_FROZEN_ENV" = from-snapshot ] || exit 13
[ "$TERM" = xterm-256color ] || exit 14
printf '%s' launched
''')
            binary.chmod(0o700)
            app = root / "Morph.app"
            subprocess.run([sys.executable, str(ROOT / "scripts/create-macos-app.py"),
                            "--binary", str(binary), "--output", str(app), "--sign-identity", "-"], check=True)
            with (app / "Contents/Info.plist").open("rb") as stream:
                info = plistlib.load(stream)
            self.assertEqual(info["MorphHomebrewFormula"], "oxund/morph/morph")
            self.assertEqual(info["MorphPythonExecutable"], sys.executable)
            self.assertEqual(info["MorphSigningIdentity"], "-")
            config = root / "config with spaces.toml"
            config.write_text('[model.text]\napi_key_env = "DEEPSEEK_API_KEY"\n'
                              '[model.vision]\napi_key_env = "VOLCENGINE_API_KEY"\n')
            command = [str(app / "Contents/Resources/launch-morph.sh"), "--handoff", str(root / "missing.sock")]
            result = subprocess.run(command, text=True, capture_output=True, check=False)
            self.assertNotEqual(result.returncode, 0)
            self.assertNotIn("launched", result.stdout)
            self.assertIn("private launch channel", result.stderr)
            # Replace only the disposable test bundle's entrypoint with a test driver
            # that uses the production handoff/exec path and a fake parent vault.
            shutil.copy2(tests, app / "Contents/MacOS/Morph")
            subprocess.run(["/usr/bin/codesign", "--force", "--sign", "-", str(app)], check=True)
            subprocess.run([str(app / "Contents/MacOS/Morph"), "--integration", str(config),
                            "workspace with spaces"], check=True, timeout=20)
            subprocess.run(["/usr/bin/codesign", "--verify", "--verbose", str(app)], check=True)
            portable = root / "Portable.app"
            subprocess.run([sys.executable, str(ROOT / "scripts/create-macos-app.py"),
                            "--output", str(portable), "--sign-identity", "-"], check=True)
            with (portable / "Contents/Info.plist").open("rb") as stream:
                self.assertEqual(plistlib.load(stream)["MorphExecutable"], "")



if __name__ == "__main__":
    unittest.main()
