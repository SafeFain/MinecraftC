"""Check task rotation in a temporary workspace without local project records."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


class TaskStateTests(unittest.TestCase):
    def test_idle_records_must_agree_with_the_index(self):
        checker = Path(__file__).resolve().parents[1] / "tools" / "task_state.py"
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for name in ("AGENTS.md", "CLAUDE.md"):
                (root / name).touch()
            (root / "TASKS.md").write_text("## Active Task\n\nNone\n", encoding="utf-8")

            def check():
                return subprocess.run([sys.executable, str(checker), "--root", directory, "check"],
                                      capture_output=True, text=True)

            for marker in ("No active task.", "当前没有活动任务。"):
                with self.subTest(marker=marker):
                    for name in ("Plan", "Progress"):
                        (root / f"{name.upper()}.md").write_text(
                            f"# Task {name}: Idle\n\n{marker}\n", encoding="utf-8")
                    result = check()
                    self.assertEqual(result.returncode, 0, result.stderr)

            (root / "PLAN.md").write_text("# Task Plan: Active\n", encoding="utf-8")
            result = check()
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("PLAN.md: disagrees", result.stderr)


if __name__ == "__main__":
    unittest.main()
