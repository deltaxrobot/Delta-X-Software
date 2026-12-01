#!/usr/bin/env python3
"""Safe app-image example: returns no objects by default; --blob enables OpenCV."""
import argparse
import os
import time
from external_detector import ExternalVision, decode_frame


def detect(frame, blob):
    # Replace this function with your model. Keep results in the received pixel space.
    if not blob:
        return []
    import cv2
    image = decode_frame(frame)
    gray = cv2.cvtColor(image, cv2.COLOR_BGR2GRAY)
    _, mask = cv2.threshold(gray, 128, 255, cv2.THRESH_BINARY)
    contours, _ = cv2.findContours(mask, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_SIMPLE)
    objects = []
    for contour in contours:
        if cv2.contourArea(contour) < 50:
            continue
        x, y, w, h = cv2.boundingRect(contour)
        objects.append(dict(type=0, label="part", confidence=1,
                            x=x+w/2, y=y+h/2, w=w, h=h))
    return objects[:300]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default=os.environ.get("DELTAX_SOCKET_HOST", "127.0.0.1"))
    parser.add_argument("--port", type=int, default=int(os.environ.get("DELTAX_SOCKET_PORT", "8844")))
    parser.add_argument("--camera", default=os.environ.get("DELTAX_CAMERA"))
    parser.add_argument("--blob", action="store_true", help="Detect bright parts with OpenCV; test in Review first")
    args = parser.parse_args()
    if not args.camera:
        parser.error("Supply --camera or DELTAX_CAMERA")
    with ExternalVision(args.host, args.port, os.environ["DELTAX_SOCKET_KEY"], args.camera) as vision:
        print("Detector connected", flush=True)
        while True:
            frame = vision.next_frame()
            if frame is None:
                time.sleep(.02)
                continue
            reply = vision.submit(frame, detect(frame, args.blob))
            print(f"frame={frame['frameId']} objects={reply['objects']} latency={reply['latencyMs']} ms", flush=True)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
