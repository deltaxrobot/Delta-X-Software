import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "script-example"))
from yolov8_detect import apply_pick_rules

try:
    import cv2
    import numpy as np
except ImportError:
    cv2 = None


@unittest.skipUnless(cv2, "Requires the YOLO runtime")
class PickRulesTest(unittest.TestCase):
    def test_mixed_classes_share_one_frame_with_an_ambiguous_pick(self):
        image = np.full((110, 320, 3), 30, np.uint8)
        for x in [48, 195, 270]:
            cv2.rectangle(image, (x-27, 35), (x+27, 65), (170,)*3, -1)
        cv2.circle(image, (120,50), 20, (170,)*3, -1)
        cv2.circle(image, (120,50), 8, (30,)*3, -1)
        for x in [184, 259, 281]:
            cv2.circle(image, (x,50), 6, (30,)*3, -1)
        def box(label, x, w, h):
            return dict(label=label, x=x, y=50, h=w, w=h, angle=0, angleKnown=False)
        boxes = [box("connector", 48, 54, 30), box("washer", 120, 40, 40),
                 box("bracket", 195, 54, 30), box("bracket", 270, 54, 30),
                 box("other", 290, 10, 10)]
        boxes.append(dict(boxes[2], confidence=.99))
        boxes[0]["heading"] = {"head":[30,50], "tail":[65,50]}
        rules = {"default":"model","classes":{"connector":"rectangle","washer":"circle","bracket":"hole"}}
        good, bad = apply_pick_rules(image, boxes, rules)
        self.assertEqual([o["label"] for o in good], ["connector","washer","bracket","other"])
        self.assertAlmostEqual(good[0]["angle"], 180, delta=1)
        self.assertEqual(len(good[0]["corners"]), 4)
        self.assertFalse(good[1]["angleKnown"])
        self.assertAlmostEqual(good[1]["x"], 120, delta=.5)
        self.assertAlmostEqual(good[2]["x"], 184, delta=.5)
        self.assertGreaterEqual(len(good[2]["outline"]), 4)
        self.assertEqual(good[3], boxes[4])
        self.assertEqual([o["reason"] for o in bad], ["Multiple holes", "Duplicate"])
        self.assertEqual(good[2]["confidence"], .99)
