"""Offline CI checks with PyYAML, jq and PowerShell 7.4+."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
import zipfile

import yaml


ROOT = Path(__file__).resolve().parents[1]
REPO = "blowingwind05/Aurora"


def workflow(name):
    path = ROOT / ".github/workflows" / (name + ".yml")
    return yaml.load(path.read_text(encoding="utf8"), Loader=yaml.BaseLoader)


def script(job, name):
    return next(step["run"] for step in job["steps"] if step.get("name") == name)


class RetryTests(unittest.TestCase):
    def test_mobile(self):
        mobile = workflow("build-mobile")
        platforms = mobile["on"]["workflow_dispatch"]["inputs"]["platform"]
        self.assertEqual(platforms["options"], ["both", "android", "ios"])
        self.assertEqual(platforms["default"], "both")
        jobs = mobile["jobs"]
        self.assertIn("inputs.platform != 'ios'", jobs["android"]["if"])
        self.assertIn("inputs.platform != 'android'", jobs["ios"]["if"])
        self.assertIn("inputs.platform == 'ios'", jobs["validate-release"]["if"])
        stage = jobs["android-release"]
        self.assertEqual(stage["needs"], "android")
        self.assertIn("github.ref == 'refs/heads/main'", stage["if"])
        self.assertNotIn("secrets.", str(stage))
        self.assertIn("apk_sha256", jobs["android"]["outputs"])
        self.assertIn("needs.android.outputs.apk_sha256", str(stage))
        self.assertEqual(stage["steps"][1]["with"]["name"], jobs["android"]["steps"][-1]["with"]["name"])
        self.assertEqual(stage["steps"][-1]["with"]["name"], "Aurora-Android-release")

    def test_mac(self):
        jobs = workflow("build-macos")["jobs"]
        stage = workflow("stage-sparkle")
        caller = jobs["sparkle"]
        self.assertEqual(caller["needs"], "build")
        self.assertEqual(caller["strategy"], jobs["build"]["strategy"])
        self.assertEqual(caller["uses"], "./.github/workflows/stage-sparkle.yml")
        self.assertEqual(set(caller["with"]), set(stage["on"]["workflow_call"]["inputs"]))
        self.assertEqual(list(caller["secrets"]), ["AURORA_SPARKLE_PRIVATE_KEY"])
        self.assertNotIn("AURORA_SPARKLE_PRIVATE_KEY", str(jobs["build"]))
        job = stage["jobs"]["stage"]
        self.assertIn('cmp - "$dmg.sha256"', script(job, "Verify exact DMG checksum"))
        self.assertIn("--previous-version", script(job, "Generate and verify Sparkle feed"))
        query = script(job, "Check main build provenance before downloading").split('--arg sha "$GITHUB_SHA" ')[1].strip()[1:-1]
        source = dict(id=12, head_repository=dict(full_name=REPO), head_branch="main",
                      path=".github/workflows/build-macos.yml", event="workflow_dispatch",
                      status="completed", conclusion="failure", head_sha="abc")
        for change, ok in [({}, True), (dict(id=13, status="in_progress"), True),
                           (dict(id=13, head_sha="different"), False), (dict(path="other"), False),
                           (dict(status="in_progress"), False), (dict(event="pull_request"), False),
                           (dict(head_branch="dev"), False), (dict(head_repository=dict(full_name="fork")), False)]:
            result = subprocess.run(["jq", "-e", "--arg", "repo", REPO, "--arg", "current", "13",
                                     "--arg", "sha", "abc", query], input=json.dumps(source | change),
                                    text=True, capture_output=True)
            self.assertEqual(result.returncode, 0 if ok else 1, result.stderr)

    def test_windows(self):
        job = workflow("build-windows")["jobs"]["build"]
        restore = next(step for step in job["steps"] if step.get("id") == "base-cache")
        self.assertNotIn("restore-keys", restore["with"])
        self.assertIn("baseline.outputs.sha256", restore["with"]["key"])
        with tempfile.TemporaryDirectory() as directory:
            tmp = Path(directory)
            name = "Aurora-Windows-x64-portable.zip"
            portable = tmp / "fixture.zip"
            data = b'{"version":"0.8.3"}'
            with zipfile.ZipFile(portable, "w") as z:
                z.writestr("AuroraWindows.json", data)
                z.writestr("SHA256SUMS.txt", hashlib.sha256(data).hexdigest() + "  AuroraWindows.json\n")
            bundle = tmp / "windows-baseline.zip"
            with zipfile.ZipFile(bundle, "w") as z:
                z.write(portable, name)
                z.writestr(name + ".sha256", hashlib.sha256(portable.read_bytes()).hexdigest() + "  " + name + "\n")
            digest = hashlib.sha256(bundle.read_bytes()).hexdigest()
            source = dict(head_repository=dict(full_name=REPO), head_branch="main",
                          path=".github/workflows/build-windows.yml", event="workflow_dispatch", conclusion="success")
            item = dict(id=66, name="Aurora-Windows-x64-integrated", digest="sha256:" + digest, expired=False)
            mock = """
$ErrorActionPreference = 'Stop'
$global:LASTEXITCODE = 0
function gh {
    if ($args[1] -like '*/zip') { throw 'Unexpected download' }
    if ($args[1] -like '*/artifacts*') { $env:LIST_JSON } else { $env:RUN_JSON }
}
"""
            def run(code, **changes):
                env = dict(os.environ, RUNNER_TEMP=directory, GITHUB_REPOSITORY=REPO, BASE_RUN="33",
                           GITHUB_OUTPUT=str(tmp / "output"), GITHUB_ENV=str(tmp / "env"), EXPECTED=digest,
                           RUN_JSON=json.dumps(source), LIST_JSON=json.dumps(dict(total_count=1, artifacts=[item])))
                return subprocess.run(["pwsh", "-NoProfile", "-Command", mock + code], cwd=ROOT,
                                      env=env | changes, capture_output=True, encoding="utf-8")

            identify = script(job, "Identify trusted Windows baseline")
            fetch = script(job, "Fetch missing or damaged Windows baseline")
            verify = script(job, "Verify previous Windows stage")
            result = run(identify + fetch + verify)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn(digest, (tmp / "output").read_text())
            self.assertIn("AURORA_PATCH_BASE=", (tmp / "env").read_text())
            self.assertNotEqual(run(identify, RUN_JSON=json.dumps(source | dict(head_branch="dev"))).returncode, 0)
            expired = dict(total_count=1, artifacts=[item | dict(expired=True)])
            self.assertNotEqual(run(identify, LIST_JSON=json.dumps(expired)).returncode, 0)
            bundle.write_bytes(b"bad")
            self.assertIn("Unexpected download", run(fetch).stderr)


if __name__ == "__main__":
    unittest.main()
