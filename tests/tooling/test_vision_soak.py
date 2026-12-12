import importlib.util
from pathlib import Path
import unittest

root = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("vision_soak", root / "tools" / "vision-soak.py")
soak = importlib.util.module_from_spec(spec)
spec.loader.exec_module(soak)


class SoakTrendTest(unittest.TestCase):
    def test_warmup_and_incomplete_hour_do_not_shift_trend(self):
        data = [{"elapsed_s": h * 3600, "delta_private_mib": delta, "yolo_private_mib": yolo}
                for h, delta, yolo in [(0, 600, 50), (1, 115, 250), (2, 115, 270),
                                       (3, 115, 290), (4, 999, 2)]]
        stats = soak.trends(data)
        self.assertEqual(stats["delta_private_mib"]["slope_mib_per_hour"], 0)
        self.assertEqual(stats["yolo_private_mib"]["assessment"], "review growth")

    def test_short_run_cannot_pass_a_long_term_assessment(self):
        self.assertIn("insufficient", soak.trends([])["delta_private_mib"]["assessment"])


if __name__ == "__main__":
    unittest.main()
