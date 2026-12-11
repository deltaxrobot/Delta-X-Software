"""Portable GPU kit checks that run without PyTorch or camera hardware."""
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "script-example" / "yolo-training"))
from train_pose import inspect_dataset, measure_directions, split_images, write_manifest


class PoseTrainingTest(unittest.TestCase):
    def setUp(self):
        temporary = TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        (self.root / "images").mkdir()
        (self.root / "labels").mkdir()
        (self.root / "classes.txt").write_text("Pin\nBolt\n", encoding="utf-8")
        self.row = "0 .5 .5 .5 .25 .7 .5 2 .3 .5 2"

    def image(self, name, row=None):
        (self.root / "images" / f"{name}.png").touch()
        if row is not None:
            (self.root / "labels" / f"{name}.txt").write_text(row, encoding="utf-8")

    def test_reviewed_only_split_and_keypoint_order(self):
        self.image("unreviewed")
        self.image("empty", "")
        self.image("a", self.row)
        self.image("b", self.row)
        self.image("rare", self.row.replace("0 ", "1 ", 1))
        classes, reviewed, skipped = inspect_dataset(self.root)
        self.assertEqual(skipped, 1)
        self.assertEqual(len(reviewed), 4)
        train, val = split_images(reviewed)
        self.assertEqual((train, val), split_images(reviewed))
        self.assertFalse(set(train) & set(val))
        self.assertIn(self.root / "images" / "rare.png", train)
        self.assertTrue(any(reviewed[p] for p in val))
        path = write_manifest(self.root, classes, train, val)
        self.assertIn("flip_idx: [0, 1]", path.read_text())
        self.assertIn("1: [head, tail]", path.read_text())
        self.assertEqual((self.root / "val.txt").read_text().splitlines(), [p.resolve().as_posix() for p in val])

    def test_jpeg_and_portable_base_names(self):
        self.image("frame", self.row)
        (self.root / "images" / "frame.png").rename(self.root / "images" / "frame.JPEG")
        self.image("other", self.row)
        self.assertEqual(len(inspect_dataset(self.root)[1]), 2)
        (self.root / "images" / "Frame.jpg").touch()
        with self.assertRaisesRegex(ValueError, "unique"):
            inspect_dataset(self.root)

    def test_circular_error_and_ambiguous_ownership(self):
        from collections import Counter

        a, b, c, d = [(x, 0, x + 10, 10) for x in (0, 20, 40, 60)]
        target = [(0, a, 359), (0, b, 0), (1, c, 15), (0, d, 30)]
        observed = [(0, a, 1), (0, b, 165), (1, c, None), (1, d, 30)]
        counts = Counter()
        errors = []
        measure_directions(target, observed, counts, errors)
        self.assertEqual(errors, [2, 165])
        self.assertEqual(counts, {"matched": 3, "reversed": 1, "unavailable": 1, "missed": 1})
        counts.clear()
        measure_directions([(0, a, 0)] * 2 + [(0, b, 0)], [(0, a, 0)] + [(0, b, 0)] * 2,
                           counts, [])
        self.assertEqual(counts, {"ambiguous": 3})

    def test_bad_landmarks_identify_the_file_and_line(self):
        for row in [self.row.replace(".7", ".3"), self.row.replace(".7", ".9"),
                    self.row.replace(".7", "nan"), self.row.replace("0 ", "2 ", 1)]:
            with self.subTest(row=row):
                self.image("sample", row)
                with self.assertRaisesRegex(ValueError, "sample.txt, line 1"):
                    inspect_dataset(self.root)


if __name__ == "__main__":
    unittest.main()
