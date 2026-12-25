"""Reconcile GitHub releases with main and the optional CNB mirror."""
import base64
import hashlib
import json
import io
import zipfile
import os
import plistlib
import re
import runpy
import subprocess
import tempfile
import xml.etree.ElementTree as ET
from pathlib import Path
from urllib.error import HTTPError
from urllib.request import Request, urlopen

from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PublicKey

from sync_cnb import ROOT, FEEDS, SPARKLE as NS, Mirror, check, download, prepare

PACKAGING = ROOT / "desktop/packaging"
export = runpy.run_path(str(PACKAGING / "Write-UpdateManifest.py"))
REPO = "blowingwind05/Aurora"
ET.register_namespace("sparkle", NS[1:-1])


OUTPUTS = (*FEEDS, "baselines.json")


def version(value):
    check(re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", value), "Invalid version")
    return tuple(map(int, value.split(".")))


def appcast(raw, arch, tag, notes, packages, key):
    # Signatures cover payload bytes, not XML. Rebuild from allowed fields only.
    check(len(raw) <= 262144 and "<!" not in raw.decode("utf-8-sig"), "Unexpected XML")
    root = ET.fromstring(raw)
    channel, = root.findall("channel")
    item, = channel.findall("item")
    target = tag[1:]
    check(root.tag == "rss" and len(list(root.iter("item"))) == 1, "Invalid RSS")
    result = ET.Element("rss", version="2.0")
    dest = ET.SubElement(result, "channel")
    ET.SubElement(dest, "title").text = "Aurora"
    out = ET.SubElement(dest, "item")
    ET.SubElement(out, "title").text = target
    if item.findtext("pubDate"):
        ET.SubElement(out, "pubDate").text = item.findtext("pubDate")
    for field, expected in (("version", target), ("shortVersionString", target),
                            ("minimumSystemVersion", None), ("hardwareRequirements", arch)):
        # Sparkle emits an architecture restriction for arm64-only builds.
        # The signed Intel feed can omit it. Never synthesize a restriction.
        if field == "hardwareRequirements" and arch == "x64" and item.find(NS + field) is None:
            continue
        node, = item.findall(NS + field)
        check(node.text == expected if expected else re.fullmatch(r"\d+(\.\d+){1,2}", node.text or ""),
              f"Invalid Sparkle {field}")
        ET.SubElement(out, NS + field).text = node.text

    full, = item.findall("enclosure")
    deltas = item.findall(NS + "deltas/enclosure")
    check(len(item.findall(NS + "deltas")) <= 1 and len(deltas) <= export["WINDOW_SIZE"]
          and len(list(root.iter("enclosure"))) == 1 + len(deltas),
          "Unexpected enclosures")
    bases = set()
    delta_parent = None
    for entry in [full, *deltas]:
        parent = out
        name = f"Aurora-{target}-macOS-{arch}.dmg"
        extra = {}
        if entry is full:
            check(NS + "deltaFrom" not in entry.attrib, "Expected full DMG")
        else:
            base = entry.attrib[NS + "deltaFrom"]
            check(version(base) < version(target) and version(base) not in bases, "Invalid delta base")
            bases.add(version(base))
            name = f"Aurora-{base}-to-{target}-macOS-{arch}.delta"
            if delta_parent is None:
                delta_parent = ET.SubElement(out, NS + "deltas")
            parent = delta_parent
            for attr in ("deltaFrom", "deltaFromSparkleExecutableSize", "deltaFromSparkleLocales"):
                if NS + attr in entry.attrib:
                    extra[NS + attr] = entry.get(NS + attr)
        url = export["DOWNLOADS"] + tag + "/" + name
        check(entry.get("url") == url and name in packages, "Unexpected Sparkle package")
        data = packages[name].read_bytes()
        check(entry.get("length") == str(len(data)), "Incorrect Sparkle length")
        signature = entry.attrib[NS + "edSignature"]
        key.verify(base64.b64decode(signature, validate=True), data)
        ET.SubElement(parent, "enclosure", {"url": url, "length": str(len(data)),
                      "type": "application/octet-stream", NS + "edSignature": signature, **extra})
    ET.SubElement(out, "description", {NS + "format": "plain-text"}).text = notes
    ET.indent(result, space="    ")
    return ET.tostring(result, encoding="utf-8", xml_declaration=True) + b"\n"


def public_key():
    public = plistlib.loads((PACKAGING / "Info.plist").read_bytes())["SUPublicEDKey"]
    return Ed25519PublicKey.from_public_bytes(base64.b64decode(public, validate=True))


def generate(release, previous, notes, packages, folder):
    tag = release["tag_name"]
    window = export["read_window"](ROOT / "updates/baselines.json")
    manifest = export["manifest"](release, previous, notes=notes, baselines=window["releases"])
    if previous["tag_name"] == tag:
        check(manifest["assets"] == previous["assets"], "Notes edit cannot change existing packages")
    key = public_key()
    feeds = {"latest.json": (json.dumps(manifest, ensure_ascii=False, indent=2) + "\n").encode()}
    for arch in ("arm64", "x64"):
        name = f"macos-{arch}.xml"
        check(name in packages, f"Missing {name}")
        raw = packages[name].read_bytes()
        feeds[name] = appcast(raw, arch, tag, notes, packages, key)
    advanced = export["advance_window"](release, window)
    feeds["baselines.json"] = (json.dumps(advanced, indent=2) + "\n").encode()
    for name, data in feeds.items():
        (folder / name).write_bytes(data)


def api(path, payload=None):
    url = "https://api.github.com/" + ("graphql" if payload else f"repos/{REPO}/{path}")
    req = Request(url, data=json.dumps(payload).encode() if payload else None,
                  headers={"Content-Type": "application/json"})
    req.add_unredirected_header("Authorization", "Bearer " + os.environ["GH_TOKEN"])
    try:
        with urlopen(req, timeout=60) as response:
            return json.load(response)
    except HTTPError as exc:
        if exc.code == 404 and path.startswith("releases/"):
            return None
        raise


def commit(head, tag, folder):
    additions = [{"path": "updates/" + name,
                  "contents": base64.b64encode((folder / name).read_bytes()).decode()}
                 for name in OUTPUTS]
    result = api("graphql", {
        "query": """mutation($input:CreateCommitOnBranchInput!){
          createCommitOnBranch(input:$input){commit{oid}}}""",
        "variables": {"input": {"branch": {"repositoryNameWithOwner": REPO, "branchName": "main"},
                                "expectedHeadOid": head, "message": {"headline": "Update feeds " + tag},
                                "fileChanges": {"additions": additions}}}})
    check(not result.get("errors"), "Cannot update main. Check branch protection or concurrent changes")
    return result["data"]["createCommitOnBranch"]["commit"]["oid"]


def snapshot(release):
    fields = ("id", "tag_name", "published_at", "draft", "prerelease", "name", "body")
    assets = sorted((a["name"], a["id"], a["state"], a["size"], a["digest"],
                     a["browser_download_url"]) for a in release["assets"])
    return tuple(release[k] for k in fields), assets


def verify_source(head, release, latest):
    live = api("releases/tags/" + release["tag_name"])
    check(live and snapshot(live) == snapshot(release), "Release changed or withdrawn")
    check(not latest or (api("releases/latest") or {}).get("id") == release["id"], "Latest changed")
    check(api("git/ref/heads/main")["object"]["sha"] == head, "main changed")


def verify_removal(event):
    source = event["release"]
    api("releases?per_page=1")  # Fail closed on repository access errors.
    for path in (str(int(source["id"])), "tags/" + source["tag_name"]):
        live = api("releases/" + path)
        check(live is None or (live["id"] == source["id"] and live["draft"]),
              "Release still published or recreated")


def pending_feeds(release, folder):
    # Bind the pending feeds to the draft ID, tagged commit and every public package.
    name = f"Aurora-feeds-{int(release['id'])}"
    tag = release["tag_name"]
    sha = api("commits/" + tag)["sha"]
    candidates = api("actions/artifacts?name=" + name)["artifacts"]
    for item in sorted(candidates, key=lambda row: row["id"], reverse=True):
        if item["expired"] or item["name"] != name:
            continue
        run = api(f"actions/runs/{int(item['workflow_run']['id'])}")
        if not (run["path"] == ".github/workflows/prepare-release.yml" and run["head_sha"] == sha
                and run["head_repository"]["full_name"] == REPO and run["head_branch"] == "main"
                and run["event"] == "workflow_dispatch" and run["conclusion"] == "success"):
            continue
        req = Request(f"https://api.github.com/repos/{REPO}/actions/artifacts/{int(item['id'])}/zip")
        req.add_unredirected_header("Authorization", "Bearer " + os.environ["GH_TOKEN"])
        with urlopen(req, timeout=60) as stream:
            raw = stream.read(2**21 + 1)
        check(len(raw) <= 2**21 and "sha256:" + hashlib.sha256(raw).hexdigest() == item["digest"],
              "Invalid pending feed archive")
        with zipfile.ZipFile(io.BytesIO(raw)) as archive:
            check(sorted(archive.namelist()) == sorted((*OUTPUTS, "receipt.json"))
                  and all(f.file_size <= 2**20 for f in archive.infolist()), "Unexpected pending files")
            receipt = json.loads(archive.read("receipt.json"))
            check(receipt == {"tag": tag, "sha": sha,
                              "files": {a["name"]: a["digest"] for a in release["assets"]}},
                  "Pending feeds do not match the published packages")
            for file in OUTPUTS:
                (folder / file).write_bytes(archive.read(file))
        return
    raise ValueError(f"No successful {name} artifact for {tag}; check retention or publish feeds manually")


def should_generate(action, release, previous, head):
    tag = release["tag_name"]
    current = previous["tag_name"]
    if action != "published" or version(tag[1:]) <= version(current[1:]):
        return False
    # A manual rollback after publication wins even over reruns of the original event.
    last = api(f"commits?sha={head}&path=updates&per_page=1")[0]
    return last["commit"]["committer"]["date"] < release["published_at"]


def run(event, kind, head, folder, repo, dry):
    action = event["action"] if kind == "release" else kind
    if kind == "release":
        source = event["release"]
        if not re.fullmatch(r"v[0-9]+\.[0-9]+\.[0-9]+", source["tag_name"]):
            return
        if action in ("deleted", "unpublished"):
            if repo and not dry and not source["prerelease"] and (action == "unpublished" or not source["draft"]):
                verify_removal(event)
                Mirror(repo, os.environ["CNB_TOKEN"], lambda: verify_removal(event)).withdraw(source["tag_name"])
            return
        if source["draft"] or source["prerelease"] or action not in ("published", "edited"):
            return

    updates = ROOT / "updates"
    previous = json.loads((updates / "latest.json").read_bytes())
    current = previous["tag_name"]
    check(re.fullmatch(r"v[0-9]+\.[0-9]+\.[0-9]+", current), "Invalid main tag")
    release = api("releases/latest")
    check(release and not release["draft"] and not release["prerelease"], "Missing stable release")
    latest = True
    if kind == "release":
        if (source["id"], source["tag_name"], source["published_at"]) != (
                release["id"], release["tag_name"], release["published_at"]):
            print("Ignoring superseded event")
            return
    elif kind == "push":
        if current != release["tag_name"]:
            latest = False
            release = api("releases/tags/" + current)
            check(release and release["tag_name"] == current, "Rollback release unavailable")
    else:
        check(kind == "workflow_dispatch" and current == release["tag_name"], "Check main feeds first")

    tag = release["tag_name"]
    auto = kind == "release" and should_generate(action, release, previous, head)
    if not auto and current != tag:
        print("No automatic advance. Waiting for a matching main feed push.")
        return
    if not auto and not repo and not dry:
        return

    def guard():
        verify_source(head, release, latest)

    guard()
    feeds = updates
    local = None
    if auto:
        assets = release["assets"]
        check(len({a["name"] for a in assets}) == len(assets), "Duplicate release files")
        local = folder / "packages"
        local.mkdir()
        feeds = folder / "feeds"
        feeds.mkdir()
        prefix = export["DOWNLOADS"] + tag + "/"
        packages = {a["name"]: download(a, prefix, local)[0] for a in assets if a["name"] not in FEEDS[1:]}
        pending = folder / "pending"
        pending.mkdir()
        pending_feeds(release, pending)
        notes = json.loads((pending / "latest.json").read_bytes())["body"]
        check(isinstance(notes, str) and notes.strip(), "Empty pending update notes")
        packages.update({name: pending / name for name in FEEDS[1:]})
        generate(release, previous, notes, packages, feeds)
        for name in OUTPUTS:
            check((feeds / name).read_bytes() == (pending / name).read_bytes(),
                  "Pending feed does not match verified release: " + name)

    files = prepare(release, feeds, folder, REPO, local, repo)
    if not auto:
        packages = {name: pair[0] for name, pair in files.items()}
        key = public_key()
        for arch in ("arm64", "x64"):
            appcast((feeds / f"macos-{arch}.xml").read_bytes(), arch, tag, "", packages, key)
    if auto and any(not (updates / name).is_file() or (feeds / name).read_bytes() != (updates / name).read_bytes()
                    for name in OUTPUTS):
        guard()
        if not dry:
            head = commit(head, tag, feeds)
            print("Published main feeds", tag, head)
    if repo and not dry:
        mirror = Mirror(repo, os.environ["CNB_TOKEN"], guard)
        mirror.sync(release, files, latest=latest, allow_publish=action != "edited")
        if action == "edited":
            return  # Metadata only. Do not upload attachments or rewrite client feeds.
        mirror.check_public(tag, {k: v for k, v in files.items() if k not in FEEDS})
        mirror.publish_feeds(tag, files)


if __name__ == "__main__":
    check(os.environ["GITHUB_REPOSITORY"] == REPO, "Unexpected repository")
    event = json.loads(Path(os.environ["GITHUB_EVENT_PATH"]).read_bytes())
    head = subprocess.check_output(["git", "rev-parse", "HEAD"], text=True).strip()
    with tempfile.TemporaryDirectory() as tmp:
        run(event, os.environ["GITHUB_EVENT_NAME"], head, Path(tmp),
            os.getenv("CNB_REPO", ""), os.environ["DRY_RUN"] != "no")
