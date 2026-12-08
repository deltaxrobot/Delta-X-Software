"""Small dependency-free client SDK for Delta X External Vision (DXV2)."""

from __future__ import annotations

import argparse
import json
import os
import socket
import time
from contextlib import contextmanager
from typing import Any, Iterable, Mapping, Optional


PROTOCOL = "DXV2"
MAX_MESSAGE_BYTES = 32 * 1024 * 1024
MAX_HEADER_BYTES = 128


class VisionProtocolError(RuntimeError):
    """Raised when a peer sends an invalid or unsupported DXV2 message."""


def _set_remaining(sock, deadline):
    if deadline is not None:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise TimeoutError("DXV2 message transfer timed out")
        sock.settimeout(remaining)


def _recv_line(sock: socket.socket, max_bytes: int = MAX_HEADER_BYTES) -> bytes:
    line = bytearray()
    while len(line) < max_bytes:
        chunk = sock.recv(1)
        if not chunk:
            raise ConnectionError("Delta X closed the connection")
        line.extend(chunk)
        if chunk == b"\n":
            return bytes(line)
    raise VisionProtocolError("DXV2 header is too long")


def receive_message(sock: socket.socket, transfer_timeout=None) -> dict[str, Any]:
    """Allow idle time between frames; bound a transfer once its first byte arrives."""
    previous = sock.gettimeout()
    first = sock.recv(1)
    if not first:
        raise ConnectionError("Delta X closed the connection")
    deadline = None if transfer_timeout is None else time.monotonic() + transfer_timeout
    try:
        header = bytearray(first)
        while header[-1] != 10 and len(header) < MAX_HEADER_BYTES:
            _set_remaining(sock, deadline)
            chunk = sock.recv(1)
            if not chunk:
                raise ConnectionError("Delta X closed the connection during the header")
            header.extend(chunk)
        fields = bytes(header[:-1]).split(b" ")
        if (header[-1] != 10 or len(fields) != 3 or fields[0] != b"DXV2"
                or not all(field.isdigit() for field in fields[1:])):
            raise VisionProtocolError("Invalid DXV2 length header")
        json_size, image_size = map(int, fields[1:])
        if not 0 < json_size <= MAX_MESSAGE_BYTES or image_size > MAX_MESSAGE_BYTES:
            raise VisionProtocolError("DXV2 message length out of range")
        message = json.loads(_read_exact(sock, json_size, deadline).decode("utf-8"))
        if not isinstance(message, dict) or message.get("protocol") != PROTOCOL or (
                type(message.get("schemaVersion")) is not int or message["schemaVersion"] != 2):
            raise VisionProtocolError("Unsupported DXV2 metadata")
        if ("payload" in message or (message.get("type") == "image") != bool(image_size)):
            raise VisionProtocolError("Unexpected DXV2 binary payload")
        if image_size:
            message["payload"] = _read_exact(sock, image_size, deadline)
        return message
    except (UnicodeDecodeError, json.JSONDecodeError) as exc:
        raise VisionProtocolError("Invalid UTF-8 JSON metadata") from exc
    finally:
        sock.settimeout(previous)


def _read_exact(sock, size, deadline):
    data = bytearray(size)
    view = memoryview(data)
    while view:
        _set_remaining(sock, deadline)
        count = sock.recv_into(view)
        if not count:
            raise ConnectionError("Delta X closed the connection during a message")
        view = view[count:]
    return data


def send_message(sock: socket.socket, message: Mapping[str, Any], binary: bytes = b"") -> None:
    payload = json.dumps(message, separators=(",", ":"), ensure_ascii=False, allow_nan=False).encode("utf-8")
    if len(payload) > MAX_MESSAGE_BYTES or len(binary) > MAX_MESSAGE_BYTES:
        raise VisionProtocolError("DXV2 message exceeds the 32 MiB limit")
    sock.sendall(f"{PROTOCOL} {len(payload)} {len(binary)}\n".encode("ascii") + payload)
    if binary:
        sock.sendall(binary)


def decode_jpeg_bytes(message: Mapping[str, Any]):
    if message.get("type") != "image" or message.get("encoding") != "jpg" or not message.get("payload"):
        raise VisionProtocolError("Expected a DXV2 JPEG image")
    return message["payload"]


def decode_image(message: Mapping[str, Any]):
    """Decode a frame to an OpenCV image; imports OpenCV/Numpy only when used."""
    try:
        import cv2
        import numpy as np
    except ImportError as exc:
        raise RuntimeError("Image decoding requires: pip install opencv-python numpy") from exc
    encoded = decode_jpeg_bytes(message)
    image = cv2.imdecode(np.frombuffer(encoded, dtype=np.uint8), cv2.IMREAD_COLOR)
    if image is None:
        raise VisionProtocolError("OpenCV could not decode the JPEG frame")
    if image.shape[:2] != (message["height"], message["width"]):
        raise VisionProtocolError("JPEG dimensions differ from the DXV2 frame")
    return image


def build_detections_message(
    frame: Mapping[str, Any],
    detections: Iterable[Mapping[str, Any]],
    coordinate_space: str = "image",
    list_name: str = "#Objects",
) -> dict[str, Any]:
    if coordinate_space not in {"image", "conveyor", "world"}:
        raise ValueError("coordinate_space must be image, conveyor, or world")
    required_metadata = ("frameId", "requestId", "trackingId")
    missing = [name for name in required_metadata if name not in frame]
    if missing:
        raise VisionProtocolError(f"Frame is missing correlation metadata: {', '.join(missing)}")
    return {
        "type": "objects",
        "protocol": PROTOCOL,
        "schemaVersion": 2,
        "frameId": frame["frameId"],
        "requestId": frame["requestId"],
        "trackingId": frame["trackingId"],
        "coordinateSpace": coordinate_space,
        "listName": list_name,
        "list": list(detections),
    }


def axis_aligned_box(class_id: int, x: float, y: float, width: float, height: float):
    """Convert a center and horizontal/vertical pixel spans to a DXV2 object."""
    return {"type": class_id, "x": x, "y": y, "w": height, "h": width,
            "angle": 0.0, "angleKnown": False}


class DeltaXVisionClient:
    """Connect, receive correlated frames, and return detector results."""

    def __init__(self, host: str = "127.0.0.1", port: int = 8844, timeout: float = 5.0):
        self.host = host
        self.port = port
        self.timeout = timeout
        self.socket: Optional[socket.socket] = None

    def connect(self) -> "DeltaXVisionClient":
        self.close()
        sock = socket.create_connection((self.host, self.port), timeout=self.timeout)
        try:
            hello = _recv_line(sock, 256).strip()
            if hello != b"deltax":
                raise VisionProtocolError(f"Unexpected Delta X greeting: {hello!r}")
            token = os.environ.get("DELTAX_VISION_SESSION", "")
            hello = f"ExternalVision DXV2 {token}" if token else "ExternalVision DXV2"
            sock.sendall((hello + "\n").encode("ascii"))
            ready = receive_message(sock, self.timeout)
            if ready.get("type") != "ready":
                raise VisionProtocolError(ready.get("message", "Detector registration rejected"))
            sock.settimeout(None)
        except BaseException:
            sock.close()
            raise
        self.socket = sock
        return self

    def close(self) -> None:
        if self.socket is not None:
            try:
                self.socket.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            self.socket.close()
            self.socket = None

    def receive_image(self) -> dict[str, Any]:
        if self.socket is None:
            raise ConnectionError("DXV2 client is not connected")
        message = receive_message(self.socket, self.timeout)
        if message.get("type") == "error":
            raise VisionProtocolError(str(message.get("message", "Delta X protocol error")))
        if message.get("type") != "image" or message.get("encoding") != "jpg":
            raise VisionProtocolError("Expected a DXV2 JPEG image")
        if any(type(message.get(key)) is not int or message[key] <= 0 for key in ("width", "height")):
            raise VisionProtocolError("Invalid DXV2 image dimensions")
        for key in ("frameId", "requestId"):
            value = message.get(key)
            if isinstance(value, str) and value.isascii() and value.isdigit() and len(value) <= 20:
                number = int(value)
            elif type(value) is int and value <= 2**53 - 1:
                number = value
            else:
                raise VisionProtocolError(f"Invalid DXV2 {key}")
            if not (0 <= number < 2**64) or (key == "frameId" and number == 0):
                raise VisionProtocolError(f"Invalid DXV2 {key}")
        target = message.get("trackingId")
        request = int(message["requestId"])
        if type(target) is not int or not (0 <= target <= 2**31 - 1 or
                (target == -1 and request == 0) or (target == -3 and request > 0)):
            raise VisionProtocolError("Invalid DXV2 trackingId/requestId combination")
        return message

    def _send(self, message):
        if self.socket is None:
            raise ConnectionError("DXV2 client is not connected")
        previous = self.socket.gettimeout()
        try:
            self.socket.settimeout(self.timeout)
            send_message(self.socket, message)
        finally:
            self.socket.settimeout(previous)

    def send_frame_error(self, frame, message):
        self._send({"type": "error", "protocol": PROTOCOL, "schemaVersion": 2,
                    "frameId": frame["frameId"], "requestId": frame["requestId"],
                    "trackingId": frame["trackingId"], "message": message[:500]})

    @contextmanager
    def inference(self, frame):
        """Report a failed capture before exiting."""
        try:
            yield
        except Exception as exc:
            self.send_frame_error(frame, str(exc).strip() or type(exc).__name__)
            raise RuntimeError(f"Inference failed on frame {frame['frameId']}: {exc}") from exc

    def send_detections(
        self,
        frame: Mapping[str, Any],
        detections: Iterable[Mapping[str, Any]],
        coordinate_space: str = "image",
        list_name: str = "#Objects",
        *, preview_rejected: list | None = None, measurement_rejected: list | None = None,
    ) -> None:
        message = build_detections_message(frame, detections, coordinate_space, list_name)
        if measurement_rejected:
            message["measurementRejected"] = measurement_rejected
        if preview_rejected:
            message["previewRejected"] = preview_rejected
        self._send(message)

    def __enter__(self) -> "DeltaXVisionClient":
        return self.connect()

    def __exit__(self, _exc_type, _exc, _traceback) -> None:
        self.close()


def run_detector(detect):
    """CLI entry point for a detect(bgr_image) callback returning DXV2 objects."""
    parser = argparse.ArgumentParser(description="Delta X external detector")
    parser.add_argument("--host", "-ip", default="127.0.0.1")
    parser.add_argument("--port", "-port", type=int, default=8844)
    args = parser.parse_args()
    with DeltaXVisionClient(args.host, args.port) as client:
        while True:
            frame = client.receive_image()
            with client.inference(frame):
                detections = list(detect(decode_image(frame)))
            client.send_detections(frame, detections)
