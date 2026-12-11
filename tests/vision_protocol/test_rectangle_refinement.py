import math
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "script-example"))
from yolov8_detect import refine_rectangle

try:
    import cv2
    import numpy as np
except ImportError:
    cv2 = None


@unittest.skipUnless(cv2, "Requires the YOLO runtime")
class RectangleRefinementTest(unittest.TestCase):
    def test_pose_assigns_direction_to_the_same_four_edges(self):
        image = np.full((100, 100), 210, np.uint8)
        cv2.rectangle(image, (20, 34), (80, 64), 40, -1)
        for head, tail, expected in [([70, 52], [31, 48], 0), ([31, 48], [70, 52], 180)]:
            box = dict(x=52, y=51, w=32, h=60, heading=dict(head=head, tail=tail))
            measured = refine_rectangle(image, box)
            self.assertIsNotNone(measured)
            self.assertLess(math.hypot(measured["x"] - 50, measured["y"] - 49), 1)
            self.assertLess(abs((measured["angle"] - expected + 180) % 360 - 180), 1)

    def test_rejects_missing_direction_nonrectangular_and_clipped_parts(self):
        image = np.zeros((100, 100), np.uint8)
        box = dict(x=50, y=50, w=60, h=60, heading=dict(head=[65,50], tail=[35,50]))
        cv2.circle(image, (50, 50), 29, 220, -1)
        self.assertIsNone(refine_rectangle(image, box))
        image.fill(0)
        cv2.rectangle(image, (0, 35), (79, 65), 220, -1)
        self.assertIsNone(refine_rectangle(image, dict(box, x=39, w=30, h=80)))
        self.assertIsNone(refine_rectangle(image, dict(box, heading=None)))
