"""Publish a tested PR's packages after a stable version bump lands on main."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
import time

# Artifact names and file suffixes differ for unsigned mobile builds.
PACKAGES = {
    "linux-x86_64": "linux-x86_64.tar.gz",
    "windows-x86_64": "windows-x86_64.zip",
    "windows-arm64": "windows-arm64.zip",
    "macos-universal": "macos-universal.tar.gz",
    "ios-device-arm64": "ios-arm64-unsigned.ipa",
    "ios-simulator-arm64": "ios-simulator-arm64.zip",
    "android-arm64": "android-arm64-unsigned.apk",
}


def output(*args):
    return subprocess.check_output(args, text=True).strip()


def find_build(repo, head, number, tree):
    # A squash merge has a new commit ID. Match the actual tree built by CI.
    api = f"repos/{repo}/actions"
    query = f"{api}/workflows/cross-platform.yml/runs?event=pull_request&head_sha={head}"
    marker = f"tested-pr-{number}-{tree}"
    for attempt in range(7):
        runs = json.loads(output("gh", "api", query))["workflow_runs"]
        run = next((r for r in runs if r["head_sha"] == head
                    and r["head_repository"]["full_name"] == repo), None)
        if run and run["status"] == "completed":
            break
        if attempt == 6:
            raise RuntimeError("No completed PR build for this head")
        time.sleep(10)
    if run["conclusion"] != "success":
        raise RuntimeError("The latest PR build did not succeed")
    run_id = str(run["id"])
    artifacts = json.loads(output("gh", "api", f"{api}/runs/{run_id}/artifacts"))["artifacts"]
    expected = {marker} | {"minecraftc-" + name for name in PACKAGES}
    missing = expected - {a["name"] for a in artifacts if not a["expired"]}
    if missing:
        raise RuntimeError(f"Missing or expired build evidence: {sorted(missing)}")
    return run_id


def packages(root, version):
    assets = []
    for name, suffix in PACKAGES.items():
        folder = root / ("minecraftc-" + name)
        path = folder / f"MinecraftC-{version}-{suffix}"
        if (folder.is_symlink() or path.is_symlink() or not path.is_file()
                or not path.stat().st_size or list(folder.iterdir()) != [path]):
            raise RuntimeError(f"Unexpected package contents for {name}")
        assets.append(path)
    return assets


def publish():
    version = os.environ["MINECRAFTC_VERSION"]
    if not version.endswith("-release") or os.environ.get("PRERELEASE") != "false":
        print(f"Skipping publication for {version}. Only stable releases are enabled.")
        return

    repo = os.environ["GITHUB_REPOSITORY"]
    sha = os.environ["MERGE_SHA"]
    tag = os.environ["RELEASE_TAG"]
    if output("git", "rev-parse", "HEAD") != sha or tag != "v" + version:
        raise RuntimeError("Release target or version mismatch")
    if output("git", "tag", "--list", tag):
        if output("git", "rev-list", "-1", "refs/tags/" + tag) != sha:
            raise RuntimeError("Refusing to move an existing version tag")
        draft = output("gh", "release", "view", tag, "--repo", repo, "--json", "isDraft",
                       "--jq", ".isDraft")
        if draft != "false":
            raise RuntimeError("Review the existing release draft before retrying")
        print(f"{tag} already published at {sha}")
        return

    tree = output("git", "rev-parse", "HEAD^{tree}")
    run_id = find_build(repo, os.environ["PR_HEAD"], os.environ["PR_NUMBER"], tree)
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        # Download only packages. Never run anything from the PR artifacts.
        subprocess.run(["gh", "run", "download", run_id, "--repo", repo, "--dir", temp,
                        "--pattern", "minecraftc-*"], check=True)
        assets = packages(root, version)
        sums = root / "SHA256SUMS"
        with sums.open("w", encoding="utf-8", newline="\n") as stream:
            for path in assets:
                with path.open("rb") as package:
                    checksum = hashlib.sha256()
                    for block in iter(lambda: package.read(1024 * 1024), b""):
                        checksum.update(block)
                    digest = checksum.hexdigest()
                stream.write(f"{digest}  {path.name}\n")
        subprocess.run(["gh", "release", "create", tag, "--repo", repo, "--target", sha,
                        "--title", f"MinecraftC {tag}", "--generate-notes", "--latest",
                        *assets, sums], check=True)


if __name__ == "__main__":
    publish()
