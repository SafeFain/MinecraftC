"""Offline checks for the merged-PR publisher. Never contact GitHub."""
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("publish_release", ROOT / "tools/publish_release.py")
release = importlib.util.module_from_spec(spec)
spec.loader.exec_module(release)


class ReleaseTests(unittest.TestCase):
    def setUp(self):
        self.build = {"id": 42, "head_repository": {"full_name": "owner/repo"},
                    "head_sha": "head", "status": "completed", "conclusion": "success"}
        names = ["tested-pr-3-tree", *("minecraftc-" + n for n in release.PACKAGES)]
        self.artifacts = [{"name": name, "expired": False} for name in names]
        self.tag = ""
        self.tag_sha = "merged"
        self.draft = "false"
        self.published = []
        self.wrong_version = False
        for mock in [
            patch.dict(os.environ, GITHUB_REPOSITORY="owner/repo", MERGE_SHA="merged",
                       PR_HEAD="head", PR_NUMBER="3", MINECRAFTC_VERSION="1.5.0-release",
                       RELEASE_TAG="v1.5.0-release", PRERELEASE="false"),
            patch.object(release, "output", side_effect=self.output),
            patch.object(release.subprocess, "run", side_effect=self.command),
            patch.object(release.time, "sleep"),
        ]:
            mock.start()
            self.addCleanup(mock.stop)

    def output(self, *args):
        if args[:2] == ("gh", "api"):
            if args[-1].endswith("/runs/42/artifacts"):
                return json.dumps({"artifacts": self.artifacts})
            self.assertIn("cross-platform.yml/runs?event=pull_request&head_sha=head", args[-1])
            return json.dumps({"workflow_runs": [self.build]})
        if args[:3] == ("gh", "release", "view"):
            return self.draft
        if args[0] == "git":
            return {"rev-parse": "merged" if args[-1] == "HEAD" else "tree",
                    "tag": self.tag, "rev-list": self.tag_sha}[args[1]]
        self.fail(args)

    def command(self, args, check):
        self.assertTrue(check)
        if args[:3] == ["gh", "run", "download"]:
            self.assertEqual(args[3], "42")
            root = Path(args[args.index("--dir") + 1])
            version = "wrong" if self.wrong_version else os.environ["MINECRAFTC_VERSION"]
            for name, suffix in release.PACKAGES.items():
                folder = root / ("minecraftc-" + name)
                folder.mkdir()
                (folder / f"MinecraftC-{version}-{suffix}").write_bytes(b"package")
            return
        self.assertEqual(args[:3], ["gh", "release", "create"])
        self.assertEqual(args[3], os.environ["RELEASE_TAG"])
        self.assertEqual(args[args.index("--target") + 1], "merged")
        self.assertEqual(args[-1].name, "SHA256SUMS")
        self.assertEqual(len(release.PACKAGES), 7)
        digest = hashlib.sha256(b"package").hexdigest()
        self.assertEqual(args[-1].read_text().splitlines(),
                         [f"{digest}  {path.name}" for path in args[-8:-1]])
        self.published.append(args)

    def test_prereleases_skip_before_git_or_github_access(self):
        for suffix in ("alpha", "alpha.1", "beta", "beta.2", "rc", "rc.2"):
            version = "1.5.0-" + suffix
            for flag in ("true", "false"):
                with self.subTest(version=version, flag=flag), patch.dict(
                        os.environ, MINECRAFTC_VERSION=version, RELEASE_TAG="v" + version,
                        PRERELEASE=flag):
                    release.publish()
        release.output.assert_not_called()
        release.subprocess.run.assert_not_called()

    def test_stable_requires_explicit_non_prerelease_metadata(self):
        for flag in ("true", "", "unknown"):
            with patch.dict(os.environ, PRERELEASE=flag):
                release.publish()
        with patch.dict(os.environ):
            del os.environ["PRERELEASE"]
            release.publish()
        release.output.assert_not_called()
        release.subprocess.run.assert_not_called()

    def test_stable_publishes_as_latest(self):
        release.publish()
        self.assertEqual(len(self.published), 1)
        self.assertIn("--latest", self.published[0])
        self.assertNotIn("--prerelease", self.published[0])

    def test_wrong_source_or_failed_build(self):
        for key, value in [("head_sha", "old"), ("head_repository", {"full_name": "fork/repo"}),
                           ("conclusion", "failure"), ("status", "in_progress")]:
            with self.subTest(key=key), patch.dict(self.build, {key: value}):
                with self.assertRaises(RuntimeError):
                    release.publish()
        self.assertFalse(self.published)

    def test_reject_unmatched_tree_and_expired_or_missing_assets(self):
        for item, change in [(0, {"name": "tested-pr-3-stale"}), (0, {"name": "tested-pr-4-tree"}),
                             (1, {"expired": True}), (2, {"name": "unrelated"})]:
            with patch.dict(self.artifacts[item], change):
                with self.assertRaises(RuntimeError):
                    release.publish()
        self.wrong_version = True
        with self.assertRaises(RuntimeError):
            release.publish()
        self.assertFalse(self.published)

    def test_rerun_never_overwrites_a_tag_or_draft(self):
        self.tag = os.environ["RELEASE_TAG"]
        release.publish()
        self.draft = "true"
        with self.assertRaises(RuntimeError):
            release.publish()
        self.tag_sha = "another-commit"
        with self.assertRaises(RuntimeError):
            release.publish()
        self.assertFalse(self.published)


if __name__ == "__main__":
    unittest.main()
