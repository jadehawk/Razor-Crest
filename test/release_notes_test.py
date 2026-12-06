#!/usr/bin/env python3
"""Host-only release notes regression tests."""

import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scripts"))
from release_notes import DEVICE_LABELS, build_notes, changes, previous_stable  # noqa: E402

SOURCE = "b" * 40
REPO = "jadehawk/Razor-Crest"
VERSION = "2.0.0-r10"
TAG = "razor-crest-v2.0.0-r10"


class ReleaseNotesTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        directory = Path(self.temp.name)
        self.assets = []
        for device in DEVICE_LABELS:
            filename = f"razor-crest-{VERSION}-{device}.bin"
            file = directory / filename
            file.write_bytes(b"\xe9" + b"\0" * 99)
            self.assets.append(file)

    @patch("release_notes.ancestor", return_value=True)
    @patch("release_notes.git")
    def test_grouped_changelog_and_compare(self, mock_git, _ancestor):
        mock_git.return_value = (
            "12345678\tfeat(plugins): add catalog notice\n"
            "34567890\tfix: repair Wi-Fi\n"
            "56789012\tperf(ttf): share font allocations\n"
            "78901234\tdocs: release notes"
        )
        notes = changes("previous", SOURCE, REPO)
        for text in ("**✨ New Features**", "**🐛 Bug Fixes**", "**⚡ Performance Improvements**",
                     "**📚 Documentation**", "feat(plugins): add catalog notice",
                     "compare/previous..." + SOURCE):
            self.assertIn(text, notes)

    @patch("release_notes.ancestor", return_value=True)
    @patch("release_notes.git")
    def test_stable_previous_release_is_nearest_ancestor(self, mock_git, _ancestor):
        mock_git.return_value = "razor-crest-v2.0.0-r9\nrazor-crest-v2.0.0-r7"
        self.assertEqual(previous_stable(VERSION, SOURCE), "razor-crest-v2.0.0-r9")

    @patch("release_notes.ancestor", return_value=True)
    @patch("release_notes.git")
    def test_stable_cross_version_baseline(self, mock_git, _ancestor):
        mock_git.return_value = "\n".join([
            "razor-crest-v2.0.0-r9", "razor-crest-v2.0.0-r12",
            "razor-crest-v2.1.0-r1", "razor-crest-v2.1.0-r2",
            "razor-crest-v2.0.0-r99-beta", "rn-v2.1.0n-abc1234",
            "razor-crest-v1.9.0-r99", "archive/razor-crest-v2.0.0-r13",
        ])
        self.assertEqual(previous_stable("2.1.0-r1", SOURCE), "razor-crest-v2.0.0-r12")
        self.assertEqual(previous_stable("2.1.0-r2", SOURCE), "razor-crest-v2.1.0-r1")

    @patch("release_notes.git")
    @patch("release_notes.ancestor")
    def test_stable_ignores_nonancestor_and_future_tags(self, mock_ancestor, mock_git):
        mock_git.return_value = "razor-crest-v2.1.0-r2\nrazor-crest-v2.1.0-r1\nrazor-crest-v2.0.0-r12"
        mock_ancestor.side_effect = lambda tag, source: tag.endswith("-r12")
        self.assertEqual(previous_stable("2.1.0-r2", SOURCE), "razor-crest-v2.0.0-r12")

    @patch("release_notes.ancestor", return_value=True)
    @patch("release_notes.git")
    def test_all_commit_categories_and_unlimited_stable(self, mock_git, _ancestor):
        prefixes = ["feat", "fix", "perf", "refactor", "docs", "build", "ci", "test", "chore"]
        rows = [f"{i:08x}\tfeat: feature {i}" for i in range(70)]
        rows += [f"{i+100:08x}\t{prefix}(scope)!: example" for i, prefix in enumerate(prefixes)]
        rows += ["abcdef12\tUnclassified change"]
        mock_git.return_value = "\n".join(rows)
        stable = changes("previous", SOURCE, REPO, max_entries=None)
        self.assertEqual(stable.count("/commit/"), len(rows))
        for heading in ("New Features", "Bug Fixes", "Performance Improvements", "Code Improvements",
                        "Documentation", "Build & Infrastructure", "Testing", "Maintenance", "Other Changes"):
            self.assertIn(heading + "**", stable)
        self.assertNotIn("additional commits", stable)
        nightly = changes("previous", SOURCE, REPO)
        self.assertEqual(nightly.count("/commit/"), 60)
        self.assertIn("20 additional commits", nightly)

    @patch("release_notes.changes", return_value="A changelog entry")
    @patch("release_notes.previous_stable", return_value="razor-crest-v2.0.0-r9")
    @patch("release_notes.ancestor", return_value=True)
    def test_stable_contains_eight_device_table_and_changelog(self, _ancestor, _previous, mock_changes):
        notes = build_notes("stable", VERSION, TAG, SOURCE, REPO, "2.0.0", self.assets)
        self.assertEqual(notes.count(" | `razor-crest-2.0.0-r10-"), 8)
        self.assertIn("### Changes since previous Stable", notes)
        self.assertIn("A changelog entry", notes)
        self.assertIsNone(mock_changes.call_args.kwargs["max_entries"])
        self.assertNotIn("-metalio-eink4-plus.bin", notes)
        self.assertIn("BOOX Picco", notes)
        self.assertIn("OnePage Reader is CrossPoint-only", notes)
        self.assertNotIn("-onepage.bin", notes)
        self.assertIn("USB app-only", notes)
        self.assertIn("| Device | Firmware asset | Size |", notes)

    @patch("release_notes.changes", return_value="Only Nightly changes")
    @patch("release_notes.ancestor", return_value=True)
    def test_nightly_uses_previous_nightly_commit(self, _ancestor, mock_changes):
        version = "2.0.0n-bbbbbbb"
        assets = []
        for file in self.assets:
            target = file.parent / file.name.replace(VERSION, version)
            target.write_bytes(file.read_bytes())
            assets.append(target)
        plus = assets[0].parent / f"razor-crest-{version}-metalio-eink4-plus.bin"
        plus.write_bytes(assets[0].read_bytes())
        assets.append(plus)
        notes = build_notes("nightly", version, "rn-v" + version, SOURCE, REPO, "2.0.0",
                            assets, previous="a" * 40)
        self.assertIn("### Changes since previous Nightly", notes)
        self.assertIn("Only Nightly changes", notes)
        self.assertEqual(notes.count(f" | `razor-crest-{version}-"), 9)
        self.assertIn("Metalio E-Ink 4 Plus", notes)
        self.assertEqual(mock_changes.call_args.args[0], "a" * 40)
        self.assertEqual(mock_changes.call_args.kwargs["max_entries"], 60)

    def test_extra_onepage_is_rejected(self):
        extra = self.assets[0].parent / f"razor-crest-{VERSION}-onepage.bin"
        extra.write_bytes(self.assets[0].read_bytes())
        with self.assertRaisesRegex(ValueError, "extra"):
            build_notes("stable", VERSION, TAG, SOURCE, REPO, "2.0.0", self.assets + [extra])

    def test_missing_picco_is_rejected(self):
        with self.assertRaisesRegex(ValueError, "missing"):
            build_notes("stable", VERSION, TAG, SOURCE, REPO, "2.0.0",
                        [f for f in self.assets if not f.name.endswith("-picco.bin")])


if __name__ == "__main__":
    unittest.main()
