#!/usr/bin/env python3
"""Ultralytics YOLO detector adapter for the correlated Delta X DXV2 protocol."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import math
import sys
import time
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from deltax_vision import DeltaXVisionClient, axis_aligned_box, decode_image


def default_model_path() -> str:
    configured = os.environ.get("DELTAX_MODEL_PATH", "").strip()
    if configured:
        return configured
    model = SCRIPT_DIR.parent / "models" / "yolov8n.pt"
    return str(model if model.is_file() else SCRIPT_DIR / "yolov8n.pt")


def parse_args():
    parser = argparse.ArgumentParser(description="YOLO External Vision adapter for Delta X")
    parser.add_argument("--host", "-ip", default="127.0.0.1")
    parser.add_argument("--port", "-port", type=int, default=8844)
    parser.add_argument("--model-path", "-model", default=default_model_path())
    parser.add_argument("--model-registry", type=Path, help=argparse.SUPPRESS)
    parser.add_argument("--remember-model", action="store_true", help=argparse.SUPPRESS)
    parser.add_argument("--confidence", type=float, default=0.25)
    parser.add_argument("--device", default=None, help="Ultralytics device, e.g. cpu, 0, 0,1")
    parser.add_argument("--show-preview", action="store_true")
    parser.add_argument("--retry-seconds", type=float, default=2.0)
    return parser.parse_args()


def head_tail_classes(model):
    """Use only model-declared head/tail semantics; two unrelated landmarks are ambiguous."""
    if model.task != "pose":
        return set()
    network = model.model
    if getattr(network, "deltax_keypoints", None) == ["head", "tail"]:
        return set(model.names)
    names = getattr(network, "kpt_names", None)
    return {class_id for class_id in model.names
            if isinstance(names, dict) and
            names.get(class_id, names.get(str(class_id))) == ["head", "tail"]}


def add_heading(box, points, image_shape):
    # A missing/occluded endpoint keeps the object visible but its heading unknown.
    box["heading"] = None
    if len(points) != 2:
        return
    height, width = image_shape
    for point in points:
        if (len(point) != 3 or not all(math.isfinite(v) for v in point)
                or point[2] < 0.5 or not (0 <= point[0] < width and 0 <= point[1] < height)):
            return
    head, tail = points
    dx, dy = head[0] - tail[0], head[1] - tail[1]
    if math.hypot(dx, dy) < 2.0:
        return
    box.update(heading={"head": head[:2], "tail": tail[:2]},
               angle=math.degrees(math.atan2(dy, dx)) % 360, angleKnown=True)


def fit_rectangle_side(gray, start, end, inside, bright):
    """Locate independent subpixel intensity steps along the interior of one side."""
    import cv2
    import numpy as np

    side = end - start
    length = np.linalg.norm(side)
    if length < 7:
        return None
    normal = np.array([-side[1], side[0]]) / length
    if np.dot(normal, inside - start) > 0:
        normal = -normal
    along = np.linspace(0.12, 0.88, min(96, max(8, round(length))))
    offsets = np.arange(-4, 4.25, 0.25)
    samples = (start + along[:, None, None] * side + offsets[None, :, None] * normal).astype(np.float32)
    intensity = cv2.remap(gray, samples[:, :, 0], samples[:, :, 1], cv2.INTER_LINEAR).astype(float)
    # A central difference across two pixels suppresses JPEG noise.
    slopes = intensity[:, :-8] - intensity[:, 8:]
    if not bright:
        slopes = -slopes
    peaks = np.argmax(slopes, axis=1)
    valid = (peaks > 0) & (peaks < slopes.shape[1] - 1) & (np.max(slopes, axis=1) >= 12)
    if valid.mean() < .8 or not all(chunk.any() for chunk in np.array_split(valid, 4)):
        return None
    points = start + along[valid, None] * side + offsets[peaks[valid] + 4, None] * normal
    dx, dy, x, y = cv2.fitLine(points.astype(np.float32), cv2.DIST_HUBER, 0, .01, .01).ravel()
    line = np.array([-dy, dx, dy*x - dx*y])
    if np.quantile(np.abs(points @ line[:2] + line[2]), .9) > 1.0:
        return None
    return line


def refine_rectangle(gray, box):
    """Find one supported quadrilateral in the pose box; return image-space geometry."""
    import cv2
    import numpy as np

    if not box.get("heading"):
        return None
    head, tail = (np.asarray(box["heading"][key], dtype=float) for key in ("head", "tail"))
    direction = head - tail
    center = np.array([box["x"], box["y"]])
    size = np.array([box["h"], box["w"]])  # DXV2 h is the horizontal pixel span.
    if size.min() < 8:
        return None
    margin = np.maximum(6, size * .17)
    limit = np.array([gray.shape[1], gray.shape[0]])
    lo = np.maximum(0, np.floor(center - size / 2 - margin)).astype(int)
    hi = np.minimum(limit, np.ceil(center + size / 2 + margin)).astype(int)
    if np.any(hi - lo < 9):
        return None
    region = gray[lo[1]:hi[1], lo[0]:hi[0]]
    _, mask = cv2.threshold(region, 0, 255, cv2.THRESH_BINARY | cv2.THRESH_OTSU)
    matches = []
    for bright, binary in ((True, mask), (False, cv2.bitwise_not(mask))):
        contours, _ = cv2.findContours(binary, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_SIMPLE)
        for contour in contours:
            x, y, w, h = cv2.boundingRect(contour)
            if min(x, y, region.shape[1]-x-w, region.shape[0]-y-h) < 3:
                continue
            # Require the silhouette to correspond to the detector's object, not an internal marking.
            overlap = np.maximum(0, np.minimum(lo + [x+w, y+h], center + size/2)
                                 - np.maximum(lo + [x, y], center - size/2)).prod()
            if overlap / (size.prod() + w * h - overlap) < .55:
                continue
            quad = cv2.approxPolyDP(contour, .018 * cv2.arcLength(contour, True), True)
            if len(quad) != 4 or not cv2.isContourConvex(quad):
                continue
            if any(cv2.pointPolygonTest(quad, tuple(p-lo), True) < -1 for p in (head, tail)):
                continue
            # A notch or partial occlusion must not turn a bounding rectangle into a precision pick.
            area = cv2.contourArea(quad)
            if area < 40 or abs(cv2.contourArea(contour) - area) > .09 * area:
                continue
            corners = quad[:, 0].astype(float)
            lines = [fit_rectangle_side(region, a, b, corners.mean(0), bright)
                     for a, b in zip(corners, np.roll(corners, -1, axis=0))]
            if any(line is None for line in lines):
                continue
            intersections = np.cross(np.roll(lines, 1, axis=0), lines)
            if np.any(np.abs(intersections[:, 2]) < .65):
                continue
            fitted = intersections[:, :2] / intersections[:, 2, None]
            if np.max(np.linalg.norm(fitted - corners, axis=1)) > 5:
                continue
            # Map the physical rectangle's center and centerline through its four corners.
            sides = np.roll(fitted, -1, axis=0) - fitted
            lengths = np.linalg.norm(sides, axis=1)
            units = sides / lengths[:, None]
            if any(np.dot(units[i], units[i+2]) > -.94 for i in (0, 1)):
                continue
            if lengths[0]+lengths[2] < lengths[1]+lengths[3]:
                fitted = np.roll(fitted, -1, axis=0)
            world = np.float32([[-1,-1],[1,-1],[1,1],[-1,1]])
            transform = cv2.getPerspectiveTransform(world, (fitted + lo).astype(np.float32))
            samples = np.float32([[[-.75,0],[0,0],[.75,0]]])
            t, c, hpt = cv2.perspectiveTransform(samples, transform)[0].astype(float)
            axis = hpt - t
            alignment = np.dot(axis, direction) / (np.linalg.norm(axis) * np.linalg.norm(direction))
            if abs(alignment) < .8:
                continue
            if alignment < 0:
                hpt, t = t, hpt
            # Width and height remain image-aligned spans for DXV2 overlays.
            spans = np.ptp(fitted, axis=0)
            dx, dy = hpt - t
            matches.append(dict(x=float(c[0]), y=float(c[1]), h=float(spans[0]), w=float(spans[1]),
                                corners=(fitted + lo).tolist(),
                                heading={"head": hpt.tolist(), "tail": t.tolist()},
                                angle=math.degrees(math.atan2(dy, dx)) % 360, angleKnown=True))
    return matches[0] if len(matches) == 1 else None


def circular_center(contour):
    """Require a complete, nearly circular rim before using its fitted center."""
    import cv2
    import numpy as np

    if len(contour) < 5 or cv2.contourArea(contour) < 32:
        return None
    center, axes, _ = cv2.fitEllipse(contour)
    if min(axes) < 5 or min(axes) < .84 * max(axes):
        return None
    radii = np.linalg.norm(contour[:, 0] - center, axis=1)
    radius = (axes[0] + axes[1]) / 4
    if np.quantile(np.abs(radii - radius), .9) > max(1.1, radius * .08):
        return None
    if cv2.contourArea(contour) < .86 * math.pi * radius**2:
        return None
    return center


def measure_round_feature(gray, box, hole):
    """Use the exterior rim or a unique enclosed circular opening of the matched part."""
    import cv2
    import numpy as np

    center = np.array([box["x"], box["y"]])
    size = np.array([box["h"], box["w"]])
    margin = np.maximum(5, size * .15)
    lo = np.maximum(0, np.floor(center - size / 2 - margin)).astype(int)
    hi = np.minimum([gray.shape[1], gray.shape[0]], np.ceil(center + size / 2 + margin)).astype(int)
    if np.any(hi - lo < 9):
        return None, "Part clipped"
    region = gray[lo[1]:hi[1], lo[0]:hi[0]]
    _, mask = cv2.threshold(region, 0, 255, cv2.THRESH_BINARY | cv2.THRESH_OTSU)
    matches = []
    for binary in (mask, cv2.bitwise_not(mask)):
        contours, tree = cv2.findContours(binary, cv2.RETR_TREE, cv2.CHAIN_APPROX_NONE)
        if tree is None:
            continue
        for i, outer in enumerate(contours):
            if tree[0, i, 3] != -1:
                continue
            x, y, w, h = cv2.boundingRect(outer)
            if min(x, y, region.shape[1]-x-w, region.shape[0]-y-h) < 2:
                continue
            overlap = np.maximum(0, np.minimum(lo + [x+w, y+h], center + size/2)
                                 - np.maximum(lo + [x, y], center - size/2)).prod()
            if overlap / (size.prod() + w*h - overlap) < .55:
                continue
            if hole:
                rims = (contours[j] for j in range(len(contours)) if tree[0,j,3] == i)
            else:
                rims = [outer]
            for rim in rims:
                pick = circular_center(rim)
                if pick is None:
                    continue
                outline = cv2.approxPolyDP(outer, max(.6, cv2.arcLength(outer, True)*.003), True)
                if not 3 <= len(outline) <= 128:
                    continue
                matches.append(dict(x=float(pick[0]+lo[0]), y=float(pick[1]+lo[1]),
                                    outline=(outline[:, 0] + lo).tolist()))
    if len(matches) == 1:
        return matches[0], ""
    if len(matches) > 1:
        return None, "Multiple holes" if hole else "Multiple rims"
    return None, "Hole unclear" if hole else "Rim unclear"


def apply_pick_rules(image, detections, rules):
    import cv2

    accepted, failed = [], []
    gray = None
    overrides = rules.get("classes", {})
    measured_parts = {}
    for box in detections:
        method = overrides.get(box["label"], rules.get("default", "model"))
        if method == "model":
            accepted.append(box)
            continue
        if gray is None:
            gray = cv2.cvtColor(image, cv2.COLOR_BGR2GRAY)
        if method == "rectangle":
            measured = refine_rectangle(gray, box)
            reason = "Edges unclear" if box.get("heading") else "Heading unclear"
        elif method in ("circle", "hole"):
            measured, reason = measure_round_feature(gray, box, method == "hole")
        else:
            measured, reason = None, "Unknown pick rule"
        if measured is None:
            failed.append(dict(box, reason=reason))
            continue
        part = box.copy()
        part.update(measured)
        if method == "circle":
            part.pop("heading", None)
            part.update(angle=0.0, angleKnown=False)
        # Two overlapping proposals can converge on the same physical feature. Merge only
        # measurements of the same class, pick position and measured silhouette.
        outline = measured.get("outline", measured.get("corners"))
        xs, ys = zip(*outline)
        signature = (part["label"], round(part["x"]), round(part["y"]),
                     round(min(xs)), round(max(xs)), round(min(ys)), round(max(ys)))
        previous = measured_parts.get(signature)
        if previous is None:
            measured_parts[signature] = len(accepted)
            accepted.append(part)
        elif part.get("confidence", 0) > accepted[previous].get("confidence", 0):
            failed.append(dict(accepted[previous], reason="Duplicate"))
            accepted[previous] = part
        else:
            failed.append(dict(part, reason="Duplicate"))
    return accepted, failed


def result_to_detections(results, frame, directed_classes=(), rectangle_gray=None):
    detections = []
    detection_index = 0
    for result in results:
        oriented = result.obb is not None
        boxes = result.obb if oriented else result.boxes
        if boxes is None:
            continue
        geometry = boxes.xywhr if oriented else boxes.xywh
        poses = (result.keypoints.data.cpu().tolist()
                 if directed_classes and result.keypoints is not None else [])
        for i, (coords, cls, conf) in enumerate(zip(geometry.cpu().tolist(), boxes.cls.cpu().tolist(),
                                                     boxes.conf.cpu().tolist())):
            class_id = int(cls)
            x, y, width, height = coords[:4]
            box = axis_aligned_box(class_id, x, y, width, height)
            if oriented:
                box.update(angle=math.degrees(coords[4]), angleKnown=True)
            elif class_id in directed_classes:
                add_heading(box, poses[i] if i < len(poses) else [], result.orig_shape)
            if rectangle_gray is not None:
                refined = refine_rectangle(rectangle_gray, box)
                if refined is None:
                    continue
                box.update(refined)
            detections.append({
                **box, "label": str(result.names[class_id]), "confidence": float(conf),
                "externalId": f"{frame['frameId']}:{detection_index}",
            })
            detection_index += 1
    return detections


def run_connected(client, model, args):
    import cv2

    directed_classes = head_tail_classes(model)
    while True:
        frame = client.receive_image()
        rules = frame.get("pickRules", {"default": "rectangle"} if frame.get("refineRectangle") else {})
        with client.inference(frame):
            image = decode_image(frame)
            confidence = frame.get("minConfidence", args.confidence)
            if type(confidence) not in (int, float) or not 0 <= confidence <= 1:
                raise ValueError("minConfidence must be a number between 0 and 1")
            floor = frame.get("previewConfidenceFloor", confidence)
            if type(floor) not in (int, float) or not 0 <= floor <= 1:
                raise ValueError("previewConfidenceFloor must be a number between 0 and 1")
            predict_args = {"conf": min(floor, confidence), "verbose": False}
            if args.device:
                predict_args["device"] = args.device
            results = model.predict(image, **predict_args)
            detections = result_to_detections(results, frame, directed_classes)
            rejected = []
            if floor < confidence:
                rejected = sorted((d for d in detections if d["confidence"] <= confidence),
                                  key=lambda d: d["confidence"], reverse=True)[:12]
                detections = [d for d in detections if d["confidence"] > confidence]
            failed = []
            if rules:
                detections, failed = apply_pick_rules(image, detections, rules)
        diagnostics = {"measurement_rejected": failed[:64]} if failed else {}
        client.send_detections(frame, detections, coordinate_space="image", preview_rejected=rejected, **diagnostics)
        print(
            f"frame={frame['frameId']} request={frame['requestId']} "
            f"tracking={frame['trackingId']} objects={len(detections)}",
            flush=True,
        )

        if args.show_preview and results:
            cv2.imshow("Delta X YOLO", results[0].plot())
            if cv2.waitKey(1) & 0xFF == ord("q"):
                return


def main():
    args = parse_args()
    if not 0.0 <= args.confidence <= 1.0:
        raise ValueError("--confidence must be between 0 and 1")
    try:
        from ultralytics import YOLO
    except ImportError as exc:
        raise RuntimeError(
            "YOLO adapter dependencies are missing. Install with: "
            "python -m pip install ultralytics opencv-python numpy"
        ) from exc

    model_path = Path(args.model_path).expanduser().resolve()
    if not model_path.is_file():
        raise FileNotFoundError(f"YOLO model not found: {model_path}")
    if args.model_registry is not None:
        # A shared project may point at arbitrary pickle-based weights. Only restore
        # weights previously chosen in the local file picker.
        digest = hashlib.sha256()
        with model_path.open("rb") as weights:
            for block in iter(lambda: weights.read(1024 * 1024), b""):
                digest.update(block)
        record = args.model_registry / digest.hexdigest()
        if args.remember_model:
            record.parent.mkdir(parents=True, exist_ok=True)
            record.touch()
        elif not record.is_file():
            raise ValueError("Select this model file to load it on this computer.")
    try:
        model = YOLO(str(model_path))
    except Exception as exc:
        raise RuntimeError(f"Could not load {model_path.name}: {exc}") from exc
    if model.task not in {"detect", "obb", "segment", "pose"}:
        raise ValueError(f"Model task '{model.task}' does not provide object boxes.")

    print("DX_CLASSES " + json.dumps(list(model.names.values())), flush=True)
    while True:
        client = DeltaXVisionClient(args.host, args.port)
        try:
            client.connect()
            print(f"DXV2 connected to {args.host}:{args.port}", flush=True)
            run_connected(client, model, args)
            return
        except KeyboardInterrupt:
            return
        except OSError as exc:
            print(f"DXV2 connection lost: {exc}; retrying...", file=sys.stderr, flush=True)
        finally:
            client.close()
        time.sleep(max(0.2, args.retry_seconds))


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, ValueError, FileNotFoundError) as exc:
        print(f"External Vision stopped: {exc}", file=sys.stderr, flush=True)
        raise SystemExit(2)
