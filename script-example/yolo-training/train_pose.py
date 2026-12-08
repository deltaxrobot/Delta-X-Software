"""Train a head/tail YOLO pose model from a Delta X dataset, on this computer."""
from __future__ import annotations

import argparse
from collections import Counter
import json
import math
from pathlib import Path
import random
import sys
import tempfile


def inspect_dataset(root: Path):
    classes = [name.strip() for name in (root / "classes.txt").read_text(encoding="utf-8-sig").splitlines()]
    if not classes or not all(classes) or len(set(classes)) != len(classes):
        raise ValueError("classes.txt needs one unique, nonempty class name per line.")
    excluded = set()
    for name in ("excluded-images.json", "trashed-images.json"):
        manifest = root / name
        if not manifest.exists():
            continue
        names = json.loads(manifest.read_text(encoding="utf-8"))
        if not isinstance(names, list) or not all(isinstance(image, str) for image in names):
            raise ValueError(f"Invalid {name}")
        excluded.update(names)
    reviewed = {}
    skipped = 0
    stems = set()
    for image in sorted((root / "images").iterdir()):
        if image.name in excluded:
            continue
        if not image.is_file() or image.suffix.lower() not in {".png", ".jpg", ".jpeg"}:
            continue
        if any(c in image.name for c in "\r\n") or image.stem.casefold() in stems:
            raise ValueError(f"Images need unique, single-line base names: {image.name!r}")
        stems.add(image.stem.casefold())
        label = root / "labels" / (image.stem + ".txt")
        if not label.is_file():
            skipped += 1
            continue
        class_ids = set()
        for line_no, line in enumerate(label.read_text(encoding="utf-8-sig").splitlines(), 1):
            fields = line.split()
            if not fields:
                continue
            try:
                class_id = int(fields[0])
                x, y, w, h, hx, hy, hv, tx, ty, tv = map(float, fields[1:])
                if not 0 <= class_id < len(classes):
                    raise ValueError("unknown class ID")
                if not all(math.isfinite(v) and 0 <= v <= 1 for v in (x, y, w, h, hx, hy, tx, ty)):
                    raise ValueError("coordinates must be normalized to [0, 1]")
                if w == 0 or h == 0 or (hx, hy) == (tx, ty) or hv != 2 or tv != 2:
                    raise ValueError("each box needs a visible, distinct head and tail")
                for px, py in [(hx, hy), (tx, ty)]:
                    if abs(px - x) > w / 2 + 1e-5 or abs(py - y) > h / 2 + 1e-5:
                        raise ValueError("keypoint outside the object box")
            except ValueError as error:
                raise ValueError(f"{label.name}, line {line_no}: {error}") from error
            class_ids.add(class_id)
        reviewed[image] = class_ids
    if sum(bool(ids) for ids in reviewed.values()) < 2:
        raise ValueError("Label objects on at least two different images for training and validation.")
    return classes, reviewed, skipped


def split_images(reviewed, seed=42):
    images = list(reviewed)
    random.Random(seed).shuffle(images)
    remaining = Counter(c for ids in reviewed.values() for c in ids)
    val = []
    target_count = max(1, round(len(images) * 0.2))
    # Start with a positive validation example, while preserving every observed class in training.
    first = next((image for image in images if reviewed[image] and
                  all(remaining[c] > 1 for c in reviewed[image])), None)
    if first is None:
        raise ValueError("Capture another labeled example of each class so both splits can include objects.")
    val.append(first)
    remaining.subtract(reviewed[first])
    for image in images:
        if len(val) == target_count:
            break
        if image != first and all(remaining[c] > 1 for c in reviewed[image]):
            val.append(image)
            remaining.subtract(reviewed[image])
    validation = set(val)
    return [p for p in images if p not in validation], val


def write_manifest(folder, classes, train, val):
    for name, paths in [("train", train), ("val", val)]:
        (folder / f"{name}.txt").write_text("".join(f"{p.resolve().as_posix()}\n" for p in paths),
                                          encoding="utf-8")
    # Ultralytics accepts YAML. JSON-quoted strings also handle spaces, quotes and Unicode.
    yaml = ["path: " + json.dumps(folder.resolve().as_posix()),
            "train: train.txt", "val: val.txt", "kpt_shape: [2, 3]", "flip_idx: [0, 1]", "names:"]
    yaml.extend(f"  {i}: {json.dumps(name, ensure_ascii=False)}" for i, name in enumerate(classes))
    yaml.append("kpt_names:")
    yaml.extend(f"  {i}: [head, tail]" for i in range(len(classes)))
    path = folder / "data.yaml"
    path.write_text("\n".join(yaml) + "\n", encoding="utf-8")
    return path


def intersection_over_union(a, b):
    overlap = max(0, min(a[2], b[2]) - max(a[0], b[0])) * max(0, min(a[3], b[3]) - max(a[1], b[1]))
    union = (a[2] - a[0]) * (a[3] - a[1]) + (b[2] - b[0]) * (b[3] - b[1]) - overlap
    return overlap / union if union > 0 else 0


def measure_directions(targets, predictions, counts, errors):
    """Class, xyxy box, heading in degrees. Exclude ambiguous matches from angle statistics."""
    matches = [[i for i, (pid, predicted, _) in enumerate(predictions)
                if pid == tid and intersection_over_union(box, predicted) >= 0.5]
               for tid, box, _ in targets]
    owners = Counter(i for candidates in matches for i in candidates)
    for (_, _, expected), candidates in zip(targets, matches):
        if not candidates:
            counts["missed"] += 1
        elif len(candidates) != 1 or owners[candidates[0]] != 1:
            counts["ambiguous"] += 1
        else:
            counts["matched"] += 1
            angle = predictions[candidates[0]][2]
            if angle is None:
                counts["unavailable"] += 1
            else:
                error = abs((angle - expected + 180) % 360 - 180)
                errors.append(error)
                counts["reversed"] += int(error > 90)


def validation_report(model, val, root, device):
    counts = dict.fromkeys(("matched", "missed", "ambiguous", "unavailable", "reversed"), 0)
    errors = []
    for path in val:
        result = model.predict(str(path), device=device, conf=0.25, verbose=False)[0]
        height, width = result.orig_shape
        targets = []
        label = root / "labels" / (path.stem + ".txt")
        for line in label.read_text(encoding="utf-8-sig").splitlines():
            if not line.strip():
                continue
            cid, x, y, w, h, hx, hy, _, tx, ty, _ = map(float, line.split())
            box = ((x - w / 2) * width, (y - h / 2) * height, (x + w / 2) * width, (y + h / 2) * height)
            angle = math.degrees(math.atan2((hy - ty) * height, (hx - tx) * width))
            targets.append((int(cid), box, angle))
        predictions = []
        for box, cid, points in zip(result.boxes.xyxy.tolist(), result.boxes.cls.tolist(),
                                    result.keypoints.data.tolist()):
            angle = None
            if len(points) == 2 and all(0 <= x < width and 0 <= y < height and conf >= 0.5
                                       for x, y, conf in points):
                (hx, hy, _), (tx, ty, _) = points
                if math.hypot(hx - tx, hy - ty) >= 2:
                    angle = math.degrees(math.atan2(hy - ty, hx - tx))
            predictions.append((int(cid), box, angle))
        measure_directions(targets, predictions, counts, errors)
    return {"validation_images": len(val), **counts, "measured": len(errors),
            "mean_absolute_error_deg": round(sum(errors) / len(errors), 2) if errors else None}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dataset", type=Path, default=Path(__file__).resolve().parent)
    parser.add_argument("--output", type=Path, help="Parent folder for new training runs (default: dataset/runs)")
    parser.add_argument("--check", action="store_true", help="Check labels and train/validation split, then exit")
    parser.add_argument("--model", default="yolo26n-pose.pt", help="Pretrained pose weights or pose architecture YAML")
    parser.add_argument("--device", default="0", help="CUDA index, cpu or mps")
    parser.add_argument("--epochs", type=int, default=100)
    parser.add_argument("--imgsz", type=int, default=640)
    parser.add_argument("--batch", type=int, default=8)
    args = parser.parse_args()
    root = args.dataset.resolve()
    classes, reviewed, skipped = inspect_dataset(root)
    train, val = split_images(reviewed)
    print(f"{len(classes)} classes, {len(train)} train, {len(val)} validation, {skipped} unreviewed images skipped.")
    if args.check:
        return

    from ultralytics import YOLO

    if min(args.epochs, args.imgsz, args.batch) < 1:
        raise ValueError("Epochs, image size and batch must be positive.")
    model = YOLO(args.model)
    if model.task != "pose":
        raise ValueError("Choose a pose model, for example yolo26n-pose.pt.")
    parent = (args.output or root / "runs").resolve()
    parent.mkdir(parents=True, exist_ok=True)
    run = Path(tempfile.mkdtemp(prefix="pose-", dir=parent))
    data = write_manifest(run, classes, train, val)
    model.train(data=str(data), project=str(parent), name=run.name, exist_ok=True, device=args.device,
                epochs=args.epochs, imgsz=args.imgsz, batch=args.batch, workers=2,
                degrees=180.0, seed=42)
    best = YOLO(str(model.trainer.best))
    best.model.deltax_keypoints = ["head", "tail"]
    output = run / "weights" / "head-tail.pt"
    best.save(output)
    restored = YOLO(str(output))
    if restored.task != "pose" or list(restored.model.kpt_shape) != [2, 3] or \
            restored.model.deltax_keypoints != ["head", "tail"]:
        raise ValueError(f"Checkpoint verification failed: {output}")
    report = validation_report(restored, val, root, args.device)
    (run / "validation-heading.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print("Validation headings:", json.dumps(report))
    print(f"Load this file in Delta X Software:\n{output}")


if __name__ == "__main__":
    try:
        main()
    except (ImportError, OSError, ValueError) as error:
        sys.exit(str(error))
