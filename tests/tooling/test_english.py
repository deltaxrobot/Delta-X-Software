"""Language validation must cover content before staging and when packaged."""
import importlib.util
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location("english", ROOT / "tools/check-english.py")
english = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(english)


class EnglishPolicyTests(unittest.TestCase):
    def test_detects_precomposed_decomposed_and_ascii_copy(self):
        for text in ("\u0110i\u1ec1u khi\u1ec3n", "Die\u0302\u0300u khie\u0302\u0309n", "kiem\x20tra"):
            errors = []
            english.inspect_text("Help.md", text, errors)
            self.assertTrue(errors)

    def test_allows_english_and_control_symbols(self):
        errors = []
        english.inspect_text("UI.cpp", "Open / Save; \u0192 procedure; \u2192; 3\u00d73; \u00b0; \u2713", errors)
        self.assertEqual(errors, [])

    def test_includes_pending_and_ignored_embedded_help(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            subprocess.run(["git", "init", "-q", str(root)], check=True)
            (root / ".gitignore").write_text("ignored-help.md\nbuild/\n", encoding="utf-8")
            (root / "tracked.md").write_text("English", encoding="utf-8")
            subprocess.run(["git", "add", "tracked.md", ".gitignore"], cwd=root, check=True)
            (root / "pending.md").write_text("English", encoding="utf-8")
            (root / "ignored-help.md").write_text("\u0110i\u1ec1u khi\u1ec3n", encoding="utf-8")
            (root / "resource.qrc").write_text(
                '<RCC><qresource><file alias="guide">ignored-help.md</file></qresource></RCC>',
                encoding="utf-8")
            (root / "build").mkdir()
            (root / "build/generated.md").write_text("Generated", encoding="utf-8")
            paths = english.project_files(root)
            self.assertIn("tracked.md", paths)
            self.assertIn("pending.md", paths)
            self.assertIn("ignored-help.md", paths)
            self.assertNotIn("build/generated.md", paths)
            errors = []
            for path in paths:
                english.inspect_text(path, (root / path).read_text(encoding="utf-8"), errors)
            self.assertTrue(any("ignored-help.md" in error for error in errors))


if __name__ == "__main__":
    unittest.main()
