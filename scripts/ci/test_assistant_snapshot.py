"""The integrated assistant ships one complete Qt translation catalog."""

import unittest
from unittest.mock import patch

import source


class AssistantSnapshot(unittest.TestCase):
    def inventory(self, paths, *, worktree=True):
        listing = ("\0".join(paths) + "\0").encode()
        responses = [listing, b"", b""] if worktree else [listing, b""]
        with patch.dict(source.os.environ, {"GITHUB_ACTIONS": "false"}), \
                patch.object(source.subprocess, "check_output", side_effect=responses):
            return source.source_files(worktree=worktree)

    def test_merged_catalog_only(self):
        official = "translations/zml_en.ts"
        fragments = [f"docs/assistant-next-wave/{n:02}.ts" for n in (1, 6, 7, 8, 9, 10, 11)]
        for worktree in (True, False):
            with self.subTest(worktree=worktree):
                self.assertEqual(self.inventory([official, *fragments], worktree=worktree), [official])
        for name in fragments:
            self.assertFalse(source.approved(name))

    def test_unknown_fragments_still_require_review(self):
        for path in ("docs/assistant-next-wave/12.ts", "docs/other/01.ts", "docs/private.ts"):
            with self.subTest(path=path), self.assertRaisesRegex(ValueError, "Review"):
                self.inventory([path])
