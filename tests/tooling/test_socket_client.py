"""Exercise the shipped DXS1 Python client against fragmented real TCP replies."""
import importlib.util
import json
from pathlib import Path
import socket
import sys
import threading
import unittest

path = Path(__file__).resolve().parents[2] / "script-example/socket-api/deltax_socket.py"
spec = importlib.util.spec_from_file_location("deltax_socket", path)
sys.path.insert(0, str(path.parent))
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


from external_detector import ExternalVision


def frame(message):
    data = json.dumps(message, ensure_ascii=False).encode()
    return b"DXS1 " + str(len(data)).encode() + b"\n" + data


def request(connection):
    stream = connection.makefile("rb", buffering=0)
    header = stream.readline()
    size = int(header[5:])
    data = bytearray()
    while len(data) < size:
        part = stream.read(size - len(data))
        if not part:
            raise EOFError
        data.extend(part)
    return json.loads(data)


class ClientTest(unittest.TestCase):
    def server(self, handler):
        listener = socket.socket()
        listener.bind(("127.0.0.1", 0))
        listener.listen(1)
        errors = []

        def run():
            try:
                with listener.accept()[0] as connection:
                    connection.sendall(b"deltax\n")
                    auth = request(connection)
                    connection.sendall(frame({"id": auth["id"], "ok": True, "result": {"mode": "read"}}))
                    handler(connection)
            except BaseException as exc:
                errors.append(exc)
            finally:
                listener.close()

        thread = threading.Thread(target=run, daemon=True)
        thread.start()
        return listener.getsockname()[1], thread, errors

    def test_unicode_frames_events_and_error_codes(self):
        def handler(connection):
            query = request(connection)
            self.assertEqual(query["params"]["key"], "External.Part")
            payload = frame({"event": "state", "data": {"state": "Ready"}}) + frame({"id": query["id"], "ok": True, "result": {"value": "caf\u00e9"}})
            for i in range(0, len(payload), 3):
                connection.sendall(payload[i:i + 3])
            query = request(connection)
            connection.sendall(frame({"id": query["id"], "ok": False, "error": {"code": "forbidden", "message": "Read only"}}))

        port, thread, errors = self.server(handler)
        with module.DeltaXSocket("127.0.0.1", port, "test-key", timeout=3) as client:
            self.assertEqual(client.call("variables.get", {"key": "External.Part"})["value"], "caf\u00e9")
            self.assertEqual(client.next_event()["event"], "state")
            with self.assertRaises(module.SocketError) as caught:
                client.call("cell.stop")
            self.assertEqual(caught.exception.code, "forbidden")
        thread.join(3)
        self.assertFalse(thread.is_alive())
        self.assertEqual(errors, [])

    def test_external_sdk_preserves_frame_identity_and_empty_results(self):
        def handler(connection):
            bind = request(connection)
            self.assertEqual(bind["method"], "vision.external.bind")
            self.assertEqual(bind["params"], {"camera": "camera-a", "mode": "app"})
            connection.sendall(frame({"id": bind["id"], "ok": True, "result": {}}))
            query = request(connection)
            metadata = {"available": True, "ticket": "unique", "frameId": "99",
                        "revision": "7", "camera": "camera-a", "payload": "jpeg"}
            connection.sendall(frame({"id": query["id"], "ok": True, "result": metadata}))
            submission = request(connection)
            self.assertEqual(submission["method"], "vision.external.submit")
            self.assertEqual(submission["params"], {"ticket": "unique", "frameId": "99",
                             "revision": "7", "camera": "camera-a", "coordinateSpace": "image", "objects": []})
            connection.sendall(frame({"id": submission["id"], "ok": True, "result": {"accepted": True}}))
        port, thread, errors = self.server(handler)
        with ExternalVision("127.0.0.1", port, "test", "camera-a") as vision:
            metadata = vision.next_frame()
            self.assertTrue(vision.submit(metadata, [])["accepted"])
        thread.join(3)
        self.assertFalse(thread.is_alive())
        self.assertEqual(errors, [])

    def test_own_capture_waits_for_worker_before_triggering(self):
        def handler(connection):
            bind = request(connection)
            self.assertEqual(bind["params"]["mode"], "own")
            connection.sendall(frame({"id": bind["id"], "ok": True, "result": {}}))
            query = request(connection)
            self.assertEqual(query["method"], "vision.external.begin")
            connection.sendall(frame({"id": query["id"], "ok": True, "result": {"available": False}}))
            query = request(connection)
            metadata = {"available": True, "ticket": "capture", "frameId": "100", "revision": "7"}
            connection.sendall(frame({"id": query["id"], "ok": True, "result": metadata}))
        port, thread, errors = self.server(handler)
        with ExternalVision("127.0.0.1", port, "test", "camera-a", mode="own") as vision:
            self.assertIsNone(vision.begin_frame())
            self.assertEqual(vision.begin_frame()["ticket"], "capture")
        thread.join(3)
        self.assertFalse(thread.is_alive())
        self.assertEqual(errors, [])

    def test_disconnect_does_not_replay(self):
        requests = []

        def handler(connection):
            requests.append(request(connection))

        port, thread, errors = self.server(handler)
        with module.DeltaXSocket("127.0.0.1", port, "test-key", timeout=3) as client:
            with self.assertRaises(module.SocketError) as caught:
                client.call("devices.command", {"device": "robot0", "command": "G28"})
            self.assertEqual(caught.exception.code, "disconnected")
        thread.join(3)
        self.assertEqual(len(requests), 1)
        self.assertEqual(errors, [])


if __name__ == "__main__":
    unittest.main()
