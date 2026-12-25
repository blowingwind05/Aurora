"""Offline CI checks with PyYAML, jq and PowerShell 7.4+."""
import json
import os
from pathlib import Path
import subprocess
import unittest

import yaml


ROOT = Path(__file__).resolve().parents[1]
REPO = "blowingwind05/Aurora"


def workflow(name):
    path = ROOT / ".github/workflows" / (name + ".yml")
    return yaml.load(path.read_text(encoding="utf8"), Loader=yaml.BaseLoader)


def script(job, name):
    return next(step["run"] for step in job["steps"] if step.get("name") == name)


class RetryTests(unittest.TestCase):
    def test_prepare_release(self):
        parent = workflow("prepare-release")
        self.assertEqual(list(parent["on"]), ["workflow_dispatch"])
        jobs = parent["jobs"]
        self.assertEqual(set(jobs["draft"]["needs"]), {"plan", "mac", "windows", "mobile"})
        self.assertIn("needs.plan.result == 'success'", jobs["draft"]["if"])
        self.assertIn("reuse_run_id", parent["on"]["workflow_dispatch"]["inputs"])
        self.assertIn("git merge-base --is-ancestor", str(jobs["plan"]["steps"]))
        self.assertEqual(jobs["mac"]["strategy"]["matrix"]["architecture"], ["arm64", "x64"])
        self.assertEqual(jobs["mac"]["strategy"]["fail-fast"], "false")
        for job in ("mac", "mobile", "windows"):
            caller = jobs[job]
            self.assertEqual(caller["needs"], "plan")
            self.assertEqual(caller["if"], "inputs.reuse_run_id == ''")
            self.assertEqual(caller["permissions"]["contents"], "read")
            called = workflow(Path(caller["uses"]).stem)["on"]["workflow_call"]
            for kind, field in (("inputs", "with"), ("secrets", "secrets")):
                spec = called.get(kind, {})
                provided = set(caller.get(field, {}))
                self.assertTrue(provided <= set(spec))
                self.assertTrue({k for k, v in spec.items() if v.get("required") == "true"} <= provided)
        steps = jobs["draft"]["steps"]
        downloaded = {s["with"]["name"] for s in steps if "download-artifact" in s.get("uses", "")}
        self.assertEqual(downloaded, {"Aurora-Windows-release", "Aurora-Android-release",
                                      "Aurora-iOS-arm64-test-unsigned", "Aurora-macOS-arm64-sparkle",
                                      "Aurora-macOS-x64-sparkle", "Aurora-Windows-x64-integrated"})
        for step in steps:
            if "download-artifact" not in step.get("uses", ""):
                continue
            if step["with"]["name"] == "Aurora-Windows-x64-integrated":
                self.assertEqual(step["if"], "inputs.reuse_run_id != ''")
            else:
                self.assertIn("inputs.reuse_run_id || github.run_id", step["with"]["run-id"])
        self.assertIn("!inputs.dry_run", steps[-2]["if"])
        self.assertIn("!inputs.dry_run", steps[-1]["if"])
        self.assertEqual(steps[-1]["with"]["name"], "${{ steps.draft.outputs.artifact }}")
        self.assertTrue(steps[-1]["with"]["path"].endswith("/pending/"))
        self.assertNotIn("secrets.", str(jobs["draft"]))

    def test_mobile(self):
        import plistlib
        import runpy
        import struct
        import tempfile
        from unittest.mock import patch
        import zipfile

        mobile = workflow("build-mobile")
        call = mobile["on"]["workflow_call"]
        self.assertEqual(mobile["permissions"], {"contents": "read", "actions": "read"})
        self.assertEqual(call["inputs"], {
            "platform": {"type": "string", "default": "both"},
            "android_release": {"type": "boolean", "default": "false"},
            "apple_runner": {"type": "string", "default": "macos-15-intel"},
        })
        self.assertEqual(list(call["secrets"]), ["AURORA_ANDROID_DEBUG_STORE_BASE64"])
        platforms = mobile["on"]["workflow_dispatch"]["inputs"]["platform"]
        self.assertEqual(platforms["options"], ["both", "android", "ios"])
        self.assertEqual(platforms["default"], "both")
        jobs = mobile["jobs"]
        self.assertIn("inputs.platform != 'ios'", jobs["android"]["if"])
        self.assertIn("inputs.platform != 'android'", jobs["ios"]["if"])
        self.assertIn("inputs.platform != 'android' && inputs.platform != 'both'", jobs["validate-release"]["if"])
        restore = script(jobs["android"], "Restore Android test signing identity")
        self.assertLess(restore.index('if [[ "$RELEASE" == true ]]'), restore.index("exit 1"))
        self.assertLess(restore.index("exit 1"), restore.index("exit 0"))
        signer = script(jobs["android"], "Require the restored signer on the tested release APK")
        self.assertIn("keytool -exportcert", signer)
        self.assertIn('"$actual" == "$expected"', signer)
        self.assertNotIn("needs", jobs["ios"])
        self.assertIn("Aurora-iOS-arm64-test-unsigned.ipa", str(jobs["ios"]))
        stage = jobs["android-release"]
        self.assertEqual(stage["needs"], "android")
        self.assertIn("github.ref == 'refs/heads/main'", stage["if"])
        self.assertNotIn("secrets.", str(stage))
        self.assertIn("apk_sha256", jobs["android"]["outputs"])
        self.assertIn("needs.android.outputs.apk_sha256", str(stage))
        self.assertEqual(stage["steps"][1]["with"]["name"], jobs["android"]["steps"][-1]["with"]["name"])
        self.assertEqual(stage["steps"][-1]["with"]["name"], "Aurora-Android-release")
        self.assertIn("github.event_name == 'workflow_dispatch'", stage["if"])
        self.assertIn("New-AndroidPatch.py", str(stage))

        verify = runpy.run_path(str(ROOT / ".github/scripts/verify_mobile.py"))
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            tools = root / "build-tools/36.0.0"
            (tools / "lib").mkdir(parents=True)
            (tools / "lib/apksigner.jar").touch()
            (tools / ("aapt.exe" if os.name == "nt" else "aapt")).touch()
            package = "io.github.blowingwind05.aurora"
            badge = f"package: name='{package}' versionCode='805' versionName='0.8.5'".encode()
            cert = b"Signer #1 certificate SHA-256 digest: " + b"a" * 64
            with patch.dict(os.environ, ANDROID_HOME=directory), patch.object(subprocess, "check_output") as sdk:
                sdk.side_effect = [badge, cert]
                verify["verify_android"](root / "test.apk", "0.8.5")
                for outputs in ([badge.replace(package.encode(), b"other")], [badge, b""],
                                [badge, cert + b"\n" + cert], [badge.replace(b"0.8.5", b"0.8.4"), cert]):
                    sdk.side_effect = outputs
                    with self.assertRaises(ValueError):
                        verify["verify_android"](root / "test.apk", "0.8.5")

            ipa = root / "test.ipa"
            info = dict(CFBundleIdentifier=package, CFBundleShortVersionString="0.8.5",
                        CFBundleVersion="805", CFBundleExecutable="Aurora",
                        CFBundlePackageType="APPL", CFBundleSupportedPlatforms=["iPhoneOS"])
            for change, command in [({}, 0x1b), ({"CFBundleIdentifier": "other"}, 0x1b),
                                    ({"CFBundleShortVersionString": "0.8.4"}, 0x1b),
                                    ({"CFBundleSupportedPlatforms": ["iPhoneSimulator"]}, 0x1b), ({}, 0x1d)]:
                with zipfile.ZipFile(ipa, "w") as archive:
                    archive.writestr("Payload/Aurora.app/Info.plist",
                                     plistlib.dumps(info | change, fmt=plistlib.FMT_BINARY))
                    archive.writestr("Payload/Aurora.app/Aurora",
                                     struct.pack("<10I16x", 0xfeedfacf, 0x0100000c, 0, 2, 1, 24, 0, 0, command, 24))
                if change or command == 0x1d:
                    with self.assertRaises(ValueError):
                        verify["verify_ios"](ipa, "0.8.5")
                else:
                    verify["verify_ios"](ipa, "0.8.5")

    def test_mac(self):
        mac = workflow("build-macos")
        call = mac["on"]["workflow_call"]
        self.assertEqual(set(call["inputs"]), {"architecture", "sparkle_prefix", "sparkle_notes",
                                               "previous_mac_release"})
        self.assertEqual(call["inputs"]["previous_mac_release"]["default"], "auto")
        self.assertEqual(set(call["secrets"]), {"AURORA_MAC_SIGNING_P12_BASE64",
                                                "AURORA_MAC_SIGNING_P12_PASSWORD",
                                                "AURORA_SPARKLE_PRIVATE_KEY"})
        self.assertEqual(mac["on"]["workflow_dispatch"]["inputs"]["architecture"]["options"],
                         ["arm64", "x64", "both"])
        for key in ("github.run_id", "inputs.architecture"):
            self.assertIn(key, mac["concurrency"]["group"])
        jobs = mac["jobs"]
        guard = script(jobs["build"], "Validate release caller before checkout")
        self.assertIn(f"{REPO}/.github/workflows/prepare-release.yml@refs/heads/main", guard)
        self.assertIn('"$GITHUB_EVENT_NAME" == workflow_dispatch', guard)
        self.assertIn('"$REQUESTED_ARCH" == arm64 || "$REQUESTED_ARCH" == x64', guard)
        attest = jobs["attest"]
        self.assertEqual(attest["strategy"], jobs["build"]["strategy"])
        stem = "Aurora-macOS-${{ matrix.architecture }}-integrated"
        self.assertEqual(attest["steps"][0]["with"]["pattern"], stem + "*")
        self.assertEqual(attest["steps"][-1]["with"]["subject-path"].splitlines(),
                         [f"artifacts/{stem}/{stem}.zip", f"artifacts/{stem}-dmg/{stem}.dmg"])
        stage = workflow("stage-sparkle")
        caller = jobs["sparkle"]
        self.assertEqual(caller["needs"], "build")
        self.assertEqual(caller["strategy"], jobs["build"]["strategy"])
        self.assertEqual(caller["uses"], "./.github/workflows/stage-sparkle.yml")
        self.assertEqual(set(caller["with"]), set(stage["on"]["workflow_call"]["inputs"]))
        self.assertEqual(list(caller["secrets"]), ["AURORA_SPARKLE_PRIVATE_KEY"])
        self.assertNotIn("AURORA_SPARKLE_PRIVATE_KEY", str(jobs["build"]))
        job = stage["jobs"]["stage"]
        uploads = [step["with"] for task in (jobs["build"], job) for step in task["steps"]
                   if step.get("uses", "").startswith("actions/upload-artifact@")]
        self.assertEqual([item["name"] for item in uploads],
                         [stem, stem + "-dmg", "Aurora-macOS-${{ inputs.architecture }}-sparkle"])
        self.assertTrue(all(item.get("overwrite") == "true" for item in uploads))
        self.assertIn("--baselines updates/baselines.json", script(job, "Generate and verify Sparkle feed"))
        self.assertIn('cmp - "$dmg.sha256"', script(job, "Verify exact DMG checksum"))
        self.assertIn("--previous-version", script(job, "Generate and verify Sparkle feed"))
        query = script(job, "Check main build provenance before downloading").split('--arg sha "$GITHUB_SHA" ')[1].strip()[1:-1]
        source = dict(id=12, head_repository=dict(full_name=REPO), head_branch="main",
                      path=".github/workflows/build-macos.yml", event="workflow_dispatch",
                      status="completed", conclusion="failure", head_sha="abc")
        for path in (source["path"], ".github/workflows/prepare-release.yml"):
            for change, ok in [({}, True), (dict(conclusion="success"), True),
                               (dict(id=13, status="in_progress"), True),
                               (dict(id=13, head_sha="different"), False), (dict(path=path + ".bak"), False),
                               (dict(status="in_progress"), False), (dict(conclusion="cancelled"), False),
                               (dict(event="pull_request"), False), (dict(event="push"), False),
                               (dict(head_branch="dev"), False), (dict(head_repository=dict(full_name="fork")), False)]:
                with self.subTest(path=path, change=change):
                    result = subprocess.run(["jq", "-e", "--arg", "repo", REPO, "--arg", "current", "13",
                                             "--arg", "sha", "abc", query],
                                            input=json.dumps(source | {"path": path} | change),
                                            text=True, capture_output=True)
                    self.assertEqual(result.returncode, 0 if ok else 1, result.stderr)

    def test_windows(self):
        windows = workflow("build-windows")
        self.assertIn("base_run_id", windows["on"]["workflow_dispatch"]["inputs"])
        self.assertEqual(windows["on"]["workflow_call"]["inputs"]["base_run_id"],
                         {"type": "string", "required": "false", "default": ""})
        self.assertEqual(windows["permissions"], {"actions": "read", "contents": "read"})
        self.assertEqual(windows["jobs"]["attest"]["permissions"],
                         {**windows["permissions"], "id-token": "write", "attestations": "write"})
        job = windows["jobs"]["build"]
        stage = next(s for s in job["steps"] if "Invoke-WindowsPatchWindow" in s.get("run", ""))
        self.assertEqual(stage["env"]["BASE_RUN"], "${{ inputs.base_run_id }}")
        self.assertIn("-BaseRunId $env:BASE_RUN", stage["run"])
        self.assertIn("$patches = @(Invoke-WindowsPatchWindow", stage["run"])
        self.assertIn('Copy-WindowsReleaseFiles -Setup $context.Setup -Patches $patches '
                      '-Destination "$env:RUNNER_TEMP/windows-release"', stage["run"])
        uploads = {s["with"]["name"]: s["with"] for s in job["steps"]
                   if s.get("uses", "").startswith("actions/upload-artifact@")}
        self.assertIn("dist/Aurora-Windows-x64-portable.zip", uploads["Aurora-Windows-x64-integrated"]["path"])
        self.assertEqual(uploads["Aurora-Windows-release"]["path"], "${{ runner.temp }}/windows-release")
        self.assertEqual(uploads["Aurora-Windows-release"]["if-no-files-found"], "error")
        self.assertIn("updates/baselines.json", stage["run"])
        self.assertIn("github.token", stage["env"]["GH_TOKEN"])
        self.assertNotIn("windows-base-v1", str(job))
        self.assertFalse(any("baseline" in step.get("with", {}).get("path", "")
                             for step in job["steps"] if "actions/cache" in step.get("uses", "")))
        self.assertIn("Test-WindowsPatchWindow.ps1", str(job))
        # Exercise the same resolver used on the runner, without credentials or downloads.
        command = """
$ErrorActionPreference = 'Stop'
. ./desktop/packaging/WindowsPatchWindow.ps1
$items = @(Read-WindowsBaselines 'updates/baselines.json')
if ($items.Count -gt 3) { throw 'Window exceeds three versions' }
$items | ForEach-Object { $_.Tag }
"""
        result = subprocess.run(["pwsh", "-NoProfile", "-Command", command], cwd=ROOT,
                                env=dict(os.environ, GITHUB_REPOSITORY=REPO), capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        rows = json.loads((ROOT / "updates/baselines.json").read_bytes())["releases"]
        self.assertEqual(result.stdout.splitlines(), [row["tag_name"] for row in rows])


if __name__ == "__main__":
    unittest.main()
