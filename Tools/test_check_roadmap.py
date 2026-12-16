"""Isolated fixtures for the read-only roadmap check."""
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

if __package__:
    from .check_roadmap import check, DOC
else:
    from check_roadmap import check, DOC

SOURCE = """\x60docs/page.md\x60 \x60openspec/changes/<change>/tasks.md\x60 \x60docs/<name>.md\x60
~~~
\x60docs/missing.md\x60
~~~
### 阶段 2：完成
| 顺序 | change | 归档 |
|---|---|---|
| 1 | \x60build-alpha\x60 | 2026-11-01（1/1） |

### 阶段 3：完成
| 项 | 状态 | 位置 |
| --- | --- | --- |
| 例 | 1/2，进行中 | \x60openspec/changes/archive/2026-11-02-use-beta/\x60 |

#### 2026-12-17 工作顺序
| 编号 | OpenSpec change | 计划截止 | 目标或结论 |
| --- | --- | --- | --- |
| A | \x60verify-gamma\x60 | 12:30 | 已归档。 |
| B | \x60work-later\x60 | 13:00 | 计划中。 |
"""


class RoadmapCheck(unittest.TestCase):
    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        (self.root / "docs").mkdir()
        (self.root / "docs/page.md").touch()
        self.archive = self.root / "openspec/changes/archive"
        (self.archive / "2026-11-01-build-alpha").mkdir(parents=True)
        self.beta = self.archive / "2026-11-02-use-beta"
        self.beta.mkdir()
        (self.beta / "tasks.md").write_text("- [X] done\n  - [ ] open\n~~~\n- [ ] example\n~~~\n", encoding="utf8")
        self.gamma = self.archive / "2026-12-17-verify-gamma"
        self.gamma.mkdir()
        (self.gamma / "tasks.md").write_text("- [x] done\n", encoding="utf8")

    def run_check(self, source=SOURCE):
        (self.root / DOC).write_text(source, encoding="utf-8-sig")
        return check(self.root)

    def test_counts_templates_code_fences_and_unstarted_plan(self):
        errors, counts = self.run_check()
        self.assertEqual(errors, [])
        self.assertEqual(counts, dict(paths=2, stage2=1, stage3=1, archived=1))

    def test_broken_paths_aggregate(self):
        errors, _ = self.run_check(SOURCE + "\x60docs/other.md\x60 \x60openspec/changes/missing/\x60")
        self.assertEqual(len(errors), 2)
        self.assertTrue(all(s.startswith("docs/ROADMAP.md:") for s in errors))

    def test_escape(self):
        self.assertTrue(self.run_check(SOURCE + "\x60openspec/changes/../../../\x60")[0])

    def test_archive_is_exact(self):
        (self.archive / "2026-11-01-build-alpha").rename(self.archive / "2026-11-01-build-alpha-later")
        self.assertTrue(self.run_check()[0])

    def test_missing_table_or_fields(self):
        for old in ("阶段 2", "阶段 3", "顺序", "位置", "1/2", "工作顺序\n| 编号 | OpenSpec change"):
            with self.subTest(old=old):
                changed = SOURCE.replace(old, "工作顺序\n| 编号 | missing" if old.startswith("工作") else "missing")
                self.assertTrue(self.run_check(changed)[0])

    def test_incorrect_progress(self):
        for fraction in ("0/2", "1/3", "2/2"):
            with self.subTest(fraction=fraction):
                self.assertTrue(self.run_check(SOURCE.replace("1/2", fraction))[0])

    def test_empty_or_missing_tasks(self):
        (self.beta / "tasks.md").write_text("", encoding="utf8")
        self.assertTrue(self.run_check()[0])
        (self.beta / "tasks.md").unlink()
        self.assertTrue(self.run_check()[0])

    def test_incomplete_archive(self):
        (self.gamma / "tasks.md").write_text("- [ ] unfinished\n", encoding="utf8")
        self.assertIn("实际 0/1", self.run_check()[0][0])

    def test_missing_recent_archive(self):
        self.assertTrue(self.run_check(SOURCE.replace("verify-gamma", "new-name"))[0])


if __name__ == "__main__":
    unittest.main()
