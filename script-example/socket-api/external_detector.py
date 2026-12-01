"""Authenticated per-camera external vision SDK (DXS1, standard library transport)."""
import base64
import os
import time
from deltax_socket import DeltaXSocket, SocketError


class ExternalVision:
    def __init__(self, host, port, key, camera, mode="app"):
        self.camera = camera
        self.mode = mode
        self.cell = DeltaXSocket(host, port, key)
        try:
            self.cell.call("vision.external.bind", {"camera": camera, "mode": mode})
        except BaseException:
            self.cell.close()
            raise

    @classmethod
    def from_environment(cls, mode="app"):
        return cls(os.environ.get("DELTAX_SOCKET_HOST", "127.0.0.1"),
                   int(os.environ.get("DELTAX_SOCKET_PORT", "8844")),
                   os.environ["DELTAX_SOCKET_KEY"], os.environ["DELTAX_CAMERA"], mode)

    def next_frame(self):
        """Poll for one app image; None means no new frame. Do not infer on an old frame."""
        frame = self.cell.call("vision.external.next", {"camera": self.camera})
        return frame if frame.get("available") else None

    def begin_frame(self):
        """Call BEFORE triggering/capturing your own camera; complete within 1000 ms."""
        frame = self.cell.call("vision.external.begin", {"camera": self.camera})
        return frame if frame.get("available") else None

    def submit(self, frame, objects, jpeg=None):
        params = {name: frame[name] for name in ("ticket", "revision", "frameId")}
        params.update(camera=self.camera, coordinateSpace="image", objects=objects)
        if jpeg is not None:
            params["payload"] = base64.b64encode(jpeg).decode("ascii")
        try:
            return self.cell.call("vision.external.submit", params)
        except SocketError as exc:
            # A mode/review transition can expire in-flight work. Drop it, never replay it.
            if exc.code == "vision_error" and ("Frame expired" in str(exc) or "freshness deadline" in str(exc)):
                return {"accepted": False, "objects": 0, "latencyMs": None, "reason": str(exc)}
            raise

    def status(self):
        return self.cell.call("vision.external.status", {"camera": self.camera})

    def close(self):
        # Closing the socket releases all of this session's detector bindings.
        self.cell.close()

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()


def decode_frame(frame):
    """OpenCV BGR image in the exact pixel space used for mapping/tracking."""
    import cv2
    import numpy as np
    image = cv2.imdecode(np.frombuffer(base64.b64decode(frame["payload"], validate=True),
                                      dtype=np.uint8), cv2.IMREAD_COLOR)
    if image is None:
        raise ValueError("Invalid frame image")
    return image
