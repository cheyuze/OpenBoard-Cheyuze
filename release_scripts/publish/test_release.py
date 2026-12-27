"""Local release tests. No network, real installer execution or repository writes."""
import contextlib
import io
import json
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch
import zipfile

import release as rel


# A minor-version rollover catches lexicographic comparisons.
OLD = "0.9.9"
NEW = "0.10.0"
TAG = "v" + NEW
PUBLISHED = "2030-01-31T18:30:00Z"
HISTORY = f"# OpenBoard 车厘子定制版 {OLD}\n\n## 上一版\n\n- 历史记录\n"
DRAFT = "# OpenBoard 车厘子定制版 未发布\n\n## 图形 & 画笔\n\n改进 [绘图] <示例>。\n\n- **画笔**更流畅\n\n---\n\n"
PAGE = '<title>原有</title><strong class="version">原有</strong><h1>已有</h1><p class="intro">导语</p><a>联系</a>'
README = f"# 产品介绍\n\n{rel.START}\n旧版\n{rel.END}\n\n版权与许可\n"


class ReleaseTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.tmp = Path(directory.name)
        self.root = self.tmp / "source path"
        (self.root / rel.HINTS).parent.mkdir(parents=True)
        root = patch.object(rel, "ROOT", self.root)
        root.start()
        self.addCleanup(root.stop)
        rel.put("version.txt", "VERSION_MAJ = 0\nVERSION_MIN = 9\nVERSION_PATCH = 9\n"
                "VERSION_TYPE = r  # stable\nVERSION_BUILD = 001122\n")
        rel.put("vcpkg.json", json.dumps({"version-string": OLD, "dependencies": ["qt"]}))
        rel.put("RELEASE_NOTES.md", DRAFT + HISTORY)
        rel.put(rel.HINTS, PAGE)
        rel.put("README.md", README)
        rel.put("update.json", rel.json_bytes(dict(
            version=OLD, baiduUrl="https://pan.baidu.com/s/manual", baiduPassword="code",
            feedbackUrl="https://example.org/form", required=True, staleKey="old")))
        self.installer = self.tmp / f"OpenBoard-cheyuze-{NEW}-x64.exe"
        self.installer.write_bytes(b"MZ" + b"A" * (1024 * 1024))
        self.output = self.tmp / "assets"

    def git(self, *args):
        return subprocess.check_output(["git", "-c", "core.hooksPath=/dev/null", "-c", "commit.gpgsign=false",
                                        "-c", "user.name=Builder", "-c", "user.email=test@example.org",
                                        *args], cwd=self.root, text=True).strip()

    def commit(self):
        rel.prepare(NEW)
        self.git("init", "-q")
        self.git("add", ".")
        self.git("commit", "-qm", "Synthetic release source")
        self.revision = rel.clean_revision()

    def package(self):
        self.commit()
        with patch.object(rel, "verify_installer") as inspect, contextlib.redirect_stdout(io.StringIO()):
            rel.bundle(installer=self.installer, output=self.output)
            inspect.assert_called_once()
        self.path = self.output / "update.json"
        self.digest = rel.receiver.digest(self.path)
        self.manifest = json.loads(self.path.read_bytes())

    def test_prepare_only_changes_build_inputs_and_is_repeatable(self):
        old = rel.text("update.json")
        rel.prepare(NEW)
        with patch.object(rel.receiver, "atomic_write") as write:
            rel.prepare(NEW)
            write.assert_not_called()
        self.assertEqual(rel.text("update.json"), old)
        self.assertEqual(rel.text("README.md"), README)
        self.assertIn("VERSION_TYPE = r  # stable", rel.text("version.txt"))
        self.assertEqual(rel.check_build(NEW).items, ["画笔更流畅"])
        self.assertIn("图形 &amp; 画笔", rel.text(rel.HINTS))
        self.assertIn("改进 [绘图] &lt;示例&gt;。", rel.text(rel.HINTS))
        self.assertIn("<a>联系</a>", rel.text(rel.HINTS))
        self.assertTrue(rel.text("RELEASE_NOTES.md").endswith(HISTORY))

    def test_invalid_version_or_missing_draft_does_not_start_edits(self):
        before = rel.text("version.txt")
        for version in ["0.9.8", "01.0.1", "0.10.0-rc", "v0.10.0", "0.10", "x", "1.1.0\n"]:
            with self.subTest(version=version), self.assertRaises(ValueError):
                rel.prepare(version)
        rel.put("RELEASE_NOTES.md", HISTORY)
        with self.assertRaises(ValueError):
            rel.prepare(NEW)
        self.assertEqual(rel.text("version.txt"), before)

    def test_deleted_history_is_not_treated_as_a_draft(self):
        rel.put("RELEASE_NOTES.md", DRAFT)
        with self.assertRaisesRegex(ValueError, "history"):
            rel.prepare(NEW)
        self.assertEqual(rel.build_version(rel.text("version.txt")), OLD)

    def test_ambiguous_or_stale_inputs_fail_closed(self):
        config = rel.text("version.txt")
        for value in (config + "VERSION_MAJ = 1\n", config.replace("= r", "= rc")):
            with self.assertRaises(ValueError):
                rel.build_version(value)
        rel.prepare(NEW)
        rel.put("vcpkg.json", json.dumps({"version-string": OLD}))
        with self.assertRaisesRegex(ValueError, "vcpkg"):
            rel.check_build(NEW)
        rel.prepare(NEW)
        rel.put(rel.HINTS, PAGE)
        with self.assertRaisesRegex(ValueError, "startup"):
            rel.check_build(NEW)

    def test_package_sources_hashes_and_verified_sync(self):
        self.package()
        self.assertEqual(len(list(self.output.iterdir())), 4)
        self.assertEqual(self.git("status", "--porcelain"), "")
        self.assertEqual(rel.published()["version"], OLD)
        self.assertEqual(self.manifest["version"], NEW)
        self.assertEqual(self.manifest["size"], self.installer.stat().st_size)
        self.assertEqual(self.manifest["sha256"], rel.receiver.digest(self.installer))
        self.assertEqual(self.manifest["url"], self.manifest["githubUrl"])
        self.assertTrue(all(NEW in u for u in self.manifest["urls"]))
        self.assertEqual(self.manifest["baiduPassword"], "code")
        self.assertFalse(self.manifest["required"])
        self.assertNotIn("staleKey", self.manifest)
        archive = self.output / self.manifest["sourceArchiveName"]
        self.assertEqual(self.manifest["sourceArchiveSha256"], rel.receiver.digest(archive))
        with zipfile.ZipFile(archive) as source:
            self.assertEqual(source.comment.decode(), self.revision)
            self.assertIn(f"OpenBoard-cheyuze-{NEW}/version.txt", source.namelist())
        with patch.object(rel, "verify_installer"):
            self.assertEqual(rel.verify(TAG, self.output, self.revision, PUBLISHED,
                                        rel.text("version.txt")), self.digest)
        rel.sync(TAG, self.path, self.digest, PUBLISHED)
        self.assertEqual((self.root / "update.json").read_bytes(), self.path.read_bytes())
        new_readme = rel.text("README.md")
        self.assertIn(f"/releases/tag/{TAG}", new_readme)
        self.assertIn(r"2030 年 2 月 1 日发布。改进 \[绘图\] &lt;示例&gt;。", new_readme)
        self.assertTrue(new_readme.startswith(README.split(rel.START)[0]))
        self.assertTrue(new_readme.endswith(README.split(rel.END)[1]))
        self.assertEqual(self.git("diff", "--name-only").splitlines(), ["README.md", "update.json"])
        with patch.object(rel.receiver, "atomic_write") as write:
            rel.sync(TAG, self.path, self.digest, PUBLISHED)
            write.assert_not_called()

    def test_bad_installer_name_dirty_build_or_occupied_output(self):
        self.commit()
        with self.assertRaisesRegex(ValueError, "Expected OpenBoard"):
            rel.bundle(installer=self.tmp / "other.exe", output=self.output)
        self.assertFalse(self.output.exists())
        self.output.mkdir()
        with self.assertRaisesRegex(ValueError, "fresh output"):
            rel.bundle(installer=self.installer, output=self.output)
        rel.put("README.md", README + "new edits")
        with self.assertRaisesRegex(ValueError, "Commit"):
            rel.bundle(installer=self.installer, output=self.tmp / "other")

    def test_mismatched_tag_or_source_is_rejected(self):
        self.package()
        for tag, revision, config in ((TAG, "f" * 40, None), (TAG, self.revision, "wrong"),
                                      ("v" + OLD, self.revision, None), (NEW, self.revision, None)):
            with self.subTest(tag=tag, revision=revision), self.assertRaises(ValueError):
                rel.verify(tag, self.output, revision, PUBLISHED, config)
        (self.output / self.manifest["sourceArchiveName"]).write_bytes(b"wrong archive")
        with self.assertRaisesRegex(ValueError, "Source SHA"):
            rel.verify(TAG, self.output, self.revision, PUBLISHED)

    def test_incorrect_windows_resource_fails_before_publication(self):
        self.commit()
        with self.assertRaisesRegex(ValueError, "VERSIONINFO"):
            rel.bundle(installer=self.installer, output=self.output)
        self.assertFalse(self.output.exists())
        self.assertEqual(rel.published()["version"], OLD)

    def test_bad_markers_or_different_site_never_touch_the_manifest(self):
        self.package()
        before = rel.text("update.json")
        with self.assertRaisesRegex(ValueError, "changed"):
            rel.sync(TAG, self.path, "0" * 64, PUBLISHED)
        for broken in (README + rel.END, README.replace(rel.END, ""), rel.END + rel.START,
                       README.replace(rel.END, "## 版权与许可\n" + rel.END)):
            rel.put("README.md", broken)
            with self.assertRaisesRegex(ValueError, "markers"):
                rel.sync(TAG, self.path, self.digest, PUBLISHED)
            self.assertEqual(rel.text("README.md"), broken)
            self.assertEqual(rel.text("update.json"), before)

    def test_rollback_or_different_files_at_same_version_are_rejected(self):
        self.package()
        for version in (NEW, "0.10.1"):
            rel.put("update.json", rel.json_bytes(dict(version=version)))
            with self.assertRaisesRegex(ValueError, "replace|rollback"):
                rel.sync(TAG, self.path, self.digest, PUBLISHED)
        self.assertEqual(rel.text("README.md"), README)

    def test_draft_only_uploads_the_verified_files_to_the_build_commit(self):
        self.package()
        (self.output / "private.log").write_bytes(b"do not publish")
        with patch.object(rel, "verify_installer"), patch.object(rel, "clean_revision", return_value=self.revision), \
                patch.object(subprocess, "check_output", side_effect=[self.revision, b"[]"]), patch.object(subprocess, "run") as gh:
            rel.draft(self.output)
            gh.assert_called_once()
            command = gh.call_args.args[0]
            self.assertEqual(command[:4], ["gh", "release", "create", TAG])
            self.assertIn("--draft", command)
            self.assertEqual(command[command.index("--target") + 1], self.revision)
            self.assertEqual(set(command[-4:]), {self.installer.name, self.manifest["sourceArchiveName"],
                                                "update.json", "SHA256SUMS.txt"})
            self.assertIn("画笔更流畅", gh.call_args.kwargs["input"].decode())
        self.assertEqual(rel.published()["version"], OLD)

    def test_draft_cannot_reuse_an_existing_tag(self):
        self.package()
        refs = json.dumps([{"ref": f"refs/tags/{TAG}"}])
        with patch.object(rel, "verify_installer"), patch.object(rel, "clean_revision", return_value=self.revision), \
                patch.object(subprocess, "check_output", side_effect=[self.revision, refs]), patch.object(subprocess, "run") as gh:
            with self.assertRaisesRegex(ValueError, "Tag already exists"):
                rel.draft(self.output)
            gh.assert_not_called()

    def test_inconsistent_update_links_status_or_summary(self):
        self.package()
        for change in (dict(urls=["https://example.org"]), dict(releaseStatus="draft"),
                       dict(summary="incorrect"), dict(title="incorrect")):
            self.path.write_bytes(rel.json_bytes({**self.manifest, **change}))
            with self.subTest(fields=list(change)), self.assertRaises(ValueError):
                rel.verify(TAG, self.output, self.revision, PUBLISHED)


if __name__ == "__main__":
    unittest.main()
