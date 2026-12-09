import json
from pathlib import Path
import socket
import sys
import threading
import time
import unittest
from contextlib import nullcontext
from types import SimpleNamespace
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "script-example"))
from deltax_vision import (DeltaXVisionClient, VisionProtocolError, build_detections_message,
                           receive_message, send_message)

VERSION = {"protocol": "DXV2", "schemaVersion": 2}
FRAME = {**VERSION, "type": "image", "encoding": "jpg", "width": 3, "height": 2,
         "source": "Cam\u00e9ra", "frameId": str(2**64 - 1), "requestId": "0", "trackingId": -1}
BODY = b"\xff\xd8\nDXV2 11 23\x00\xff\xd9"


class VisionWireTest(unittest.TestCase):
    def test_yolo_uses_each_frames_threshold_and_preserves_cli_default(self):
        from yolov8_detect import run_connected

        client = Mock()
        client.receive_image.side_effect = [FRAME, {**FRAME, "minConfidence": 1.0},
                                            {**FRAME, "minConfidence": 0.0}, EOFError()]
        client.inference.side_effect = lambda frame: nullcontext()
        model = Mock()
        model.predict.return_value = []
        options = SimpleNamespace(device="cpu", confidence=0.35, show_preview=False)
        with patch.dict(sys.modules, {"cv2": Mock()}), patch("yolov8_detect.decode_image"), patch("builtins.print"):
            with self.assertRaises(EOFError):
                run_connected(client, model, options)
        self.assertEqual([call.kwargs["conf"] for call in model.predict.call_args_list], [0.35, 1.0, 0.0])
        self.assertEqual(client.send_detections.call_count, 3)

    def test_yolo_preview_keeps_rejected_boxes_out_of_detection_list(self):
        from yolov8_detect import run_connected

        frame = {**FRAME, "minConfidence": 0.75, "previewConfidenceFloor": 0.10}
        client = Mock()
        client.receive_image.side_effect = [frame, EOFError()]
        client.inference.return_value = nullcontext()
        options = SimpleNamespace(device=None, confidence=0.25, show_preview=False)
        boxes = [{"label": "part", "confidence": n / 100} for n in range(60, 81)]
        model = Mock()
        with patch.dict(sys.modules, {"cv2": Mock()}), patch("yolov8_detect.decode_image"), \
             patch("yolov8_detect.result_to_detections", return_value=boxes), patch("builtins.print"):
            with self.assertRaises(EOFError):
                run_connected(client, model, options)
        self.assertEqual(model.predict.call_args.kwargs["conf"], 0.10)
        client.send_detections.assert_called_once_with(
            frame, boxes[16:], coordinate_space="image", preview_rejected=boxes[4:16][::-1])

    def test_head_tail_pose_decodes_reversed_and_occluded_parts(self):
        from yolov8_detect import result_to_detections, head_tail_classes

        def tensor(rows):
            return SimpleNamespace(cpu=lambda: SimpleNamespace(tolist=lambda: rows))

        network = SimpleNamespace(deltax_keypoints=["head", "tail"])
        model = SimpleNamespace(task="pose", model=network, names={0: "part"})
        boxes = SimpleNamespace(xywh=tensor([[20, 40, 7, 18]] * 3),
                                cls=tensor([0] * 3), conf=tensor([.96] * 3))
        head, tail = [20, 46, .94], [20, 34, .87]
        coords = [[head, tail], [tail, head], [head, [20, 34, .2]]]
        result = SimpleNamespace(obb=None, boxes=boxes, names=model.names, orig_shape=(100, 100),
                                 keypoints=SimpleNamespace(data=tensor(coords)))
        first, second, occluded = result_to_detections([result], FRAME, head_tail_classes(model))
        self.assertEqual((first["angle"], second["angle"]), (90.0, 270.0))
        self.assertEqual(first["heading"], {"head": head[:2], "tail": tail[:2]})
        self.assertTrue(first["angleKnown"])
        self.assertFalse(occluded["angleKnown"])
        self.assertIsNone(occluded["heading"])
        del network.deltax_keypoints
        self.assertFalse(head_tail_classes(model))
        self.assertNotIn("heading", result_to_detections([result], FRAME)[0])
        # OBB supplies an axis, but does not identify the head on that axis.
        result.obb = SimpleNamespace(xywhr=tensor([[20, 40, 7, 18, 1.0]]),
                                     cls=tensor([0]), conf=tensor([.91]))
        axial = result_to_detections([result], FRAME)[0]
        self.assertTrue(axial["angleKnown"])
        self.assertNotIn("heading", axial)
        self.assertAlmostEqual(axial["angle"], 57.2957795)

    def test_split_and_coalesced_binary_frames(self):
        raw = json.dumps(FRAME, ensure_ascii=False).encode()
        packet = f"DXV2 {len(raw)} {len(BODY)}\n".encode() + raw + BODY
        sender, receiver = socket.socketpair()
        with sender, receiver:
            def write():
                for chunk in (packet[:2], packet[2:10], packet[10:-4], packet[-4:] + packet):
                    sender.sendall(chunk)
                    time.sleep(0.01)
            thread = threading.Thread(target=write)
            thread.start()
            for _ in range(2):
                self.assertEqual(receive_message(receiver), {**FRAME, "payload": BODY})
            thread.join()

    def test_detection_preserves_identity_and_empty_list(self):
        result = build_detections_message(FRAME, [])
        self.assertEqual(result, {**VERSION, "type": "objects", "frameId": str(2**64-1),
                                  "requestId": "0", "trackingId": -1, "coordinateSpace": "image",
                                  "listName": "#Objects", "list": []})

    def test_idle_allowed_but_incomplete_binary_times_out(self):
        sender, receiver = socket.socketpair()
        with sender, receiver:
            def write():
                time.sleep(0.15)
                send_message(sender, {**VERSION, "type": "ready"})
            thread = threading.Thread(target=write)
            thread.start()
            self.assertEqual(receive_message(receiver, 0.1)["type"], "ready")
            thread.join()
            raw = json.dumps(FRAME).encode()
            sender.sendall(f"DXV2 {len(raw)} 1000\n".encode() + raw + b"partial")
            with self.assertRaises((TimeoutError, socket.timeout)):
                receive_message(receiver, 0.1)
            self.assertIsNone(receiver.gettimeout())

    def test_reject_invalid_lengths_and_truncated_frame(self):
        for header in (b"DXV1 10\n", b"DXV2 +1 0\n", b"DXV2 0 0\n", b"DXV2 2 -1\n",
                       b"DXV2 33554433 0\n", b"DXV2 4 33554433\n", b"D" * 128):
            sender, receiver = socket.socketpair()
            with self.subTest(header=header), sender, receiver:
                sender.sendall(header)
                with self.assertRaises(VisionProtocolError):
                    receive_message(receiver)
        sender, receiver = socket.socketpair()
        with sender, receiver:
            sender.sendall(b"DXV2 8 0\n{")
            sender.shutdown(socket.SHUT_WR)
            with self.assertRaises(ConnectionError):
                receive_message(receiver)

    def test_invalid_schema_body_or_identity(self):
        for changes, body in (({"schemaVersion": 1}, BODY), ({"schemaVersion": True}, BODY),
                              ({"width": 0}, BODY), ({"trackingId": -3}, BODY),
                              ({"frameId": 2**53}, BODY), ({"type": "ready"}, BODY),
                              ({"payload": "base64?"}, BODY), ({}, b"")):
            sender, receiver = socket.socketpair()
            with self.subTest(changes=changes), sender, receiver:
                client = DeltaXVisionClient()
                client.socket = receiver
                send_message(sender, {**FRAME, **changes}, body)
                with self.assertRaises(VisionProtocolError):
                    client.receive_image()

    def test_inference_failure_replies_once(self):
        sender, receiver = socket.socketpair()
        with sender, receiver:
            client = DeltaXVisionClient()
            client.socket = sender
            with self.assertRaisesRegex(RuntimeError, "Inference failed"):
                with client.inference(FRAME):
                    raise ValueError("Model input rejected")
            error = receive_message(receiver)
            self.assertEqual(error, {**VERSION, "type": "error", "message": "Model input rejected",
                                     **{key: FRAME[key] for key in ("frameId", "requestId", "trackingId")}})
            receiver.setblocking(False)
            with self.assertRaises(BlockingIOError):
                receiver.recv(1)


if __name__ == "__main__":
    unittest.main()
