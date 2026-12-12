#!/usr/bin/env python3
"""Measure continuous Delta X / YOLO inference with a prerecorded image."""
import argparse
from collections import deque
import csv
import ctypes
from functools import cache
import hashlib
import json
import os
from pathlib import Path
import secrets
import signal
from statistics import mean, median
import subprocess
import sys
from threading import Thread
import time
from datetime import datetime, timezone



def utc():
    return datetime.now(timezone.utc).isoformat(timespec="seconds")


def save(path, value):
    tmp = path.with_suffix(".tmp")
    tmp.write_text(json.dumps(value, indent=2) + "\n", encoding="utf-8")
    tmp.replace(path)


class MacUsage(ctypes.Structure):
    # sys/resource.h, rusage_info_v0
    _fields_ = [("uuid", ctypes.c_uint8 * 16)] + [
        (key, ctypes.c_uint64) for key in (
            "user", "system", "idle_wakes", "interrupt_wakes", "pageins",
            "wired", "resident", "footprint", "start", "exit")]


@cache
def mac_rusage():
    return ctypes.CDLL("/usr/lib/libproc.dylib").proc_pid_rusage


def memory(pid):
    import psutil
    process = psutil.Process(pid)
    rss = process.memory_info().rss
    if sys.platform == "darwin":
        usage = MacUsage()
        if mac_rusage()(pid, 0, ctypes.byref(usage)):
            raise RuntimeError(f"Cannot measure physical footprint for PID {pid}")
        private = usage.footprint
    else:
        private = process.memory_full_info().uss
    return round(rss / 2**20, 2), round(private / 2**20, 2)


def trends(samples):
    result = {}
    for key in ("delta_private_mib", "yolo_private_mib"):
        hours = {}
        for sample in samples:
            hour = int(float(sample["elapsed_s"]) // 3600)
            if hour >= 1:
                hours.setdefault(hour, []).append(float(sample[key]))
        # Use only complete hours after warm-up. An endpoint at exactly 48 h
        # belongs to the next (incomplete) bucket.
        end = float(samples[-1]["elapsed_s"]) if samples else 0
        buckets = sorted(h for h in hours if h + 1 <= end / 3600)
        if len(buckets) < 3:
            result[key] = {"assessment": "insufficient full hours after warm-up"}
            continue
        values = [median(hours[h]) for h in buckets]
        x_mean, y_mean = mean(buckets), mean(values)
        slope = sum((h - x_mean) * (v - y_mean) for h, v in zip(buckets, values)) / sum(
            (h - x_mean) ** 2 for h in buckets)
        gain = values[-1] - values[0]
        result[key] = {
            "first_hour_median_mib": round(values[0], 2),
            "last_hour_median_mib": round(values[-1], 2),
            "slope_mib_per_hour": round(slope, 3),
            "assessment": "review growth" if gain >= 32 and slope >= 0.5 else "below review threshold",
        }
    return result


def stop(child):
    if child is not None and child.poll() is None:
        child.terminate()
        try:
            child.wait(10)
        except subprocess.TimeoutExpired:
            child.kill()
            child.wait()


def collect_errors(stream, errors):
    with stream:
        for line in stream:
            errors.append(line[-512:].decode(errors="replace").strip())


def checksum(path):
    digest = hashlib.sha256()
    with path.open("rb") as file:
        for block in iter(lambda: file.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("app", "model", "image", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--hours", type=float, default=48)
    parser.add_argument("--interval-ms", type=int, default=500)
    parser.add_argument("--sample-seconds", type=int, default=60)
    parser.add_argument("--device", default="cpu")
    args = parser.parse_args()
    if not 0 < args.hours <= 72 or not 10 <= args.interval_ms <= 10000 or not 1 <= args.sample_seconds <= 60:
        parser.error("Use at most 72 hours, 10–10000 ms between images and 1–60 s between samples")
    app, model, image, out = (p.resolve() for p in (args.app, args.model, args.image, args.output))
    adapter = Path(__file__).resolve().parents[1] / "script-example" / "yolov8_detect.py"
    if not all(p.is_file() for p in (app, model, image, adapter)):
        parser.error("The diagnostic executable, model, image and YOLO adapter must exist")
    if not app.name.startswith("DeltaXVisionSoak"):
        parser.error("Use the isolated DeltaXVisionSoak executable")
    import psutil  # Fail before creating the run directory if the runtime is incomplete.
    out.mkdir(parents=True, exist_ok=False)
    env = {**os.environ, "QT_QPA_PLATFORM": "offscreen", "YOLO_CONFIG_DIR": str(out / "yolo-config"),
           "DELTAX_VISION_SESSION": secrets.token_hex(24), "OMP_NUM_THREADS": "2"}
    metadata = {"started_utc": utc(), "monitor_pid": os.getpid(), "hours": args.hours,
                "app": str(app), "app_sha256": checksum(app), "model": str(model),
                "model_sha256": checksum(model), "image": str(image), "image_sha256": checksum(image),
                "device": args.device, "monitor_version": psutil.__version__,
                "capture_interval_ms": args.interval_ms, "sample_seconds": args.sample_seconds,
                "private_metric": "physical footprint" if sys.platform == "darwin" else "USS"}
    status = out / "status.json"
    delta = yolo = None
    errors = deque(maxlen=12)
    error_reader = None
    startup = time.monotonic()
    started = None
    state = {}
    last_sample = {}
    outcome, reason = "failed", "startup did not complete"
    def cancel(*_):
        raise KeyboardInterrupt
    signal.signal(signal.SIGTERM, cancel)
    try:
        save(status, {**metadata, "state": "starting"})
        delta = subprocess.Popen([str(app), str(image), str(args.interval_ms)], cwd=out, env=env,
                                 stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        metadata["delta_pid"] = delta.pid
        progress = time.monotonic()
        next_sample = last_count = 0
        last_wall = time.time()
        with (out / "samples.csv").open("x", newline="", encoding="utf-8") as file:
            writer = None
            while True:
                now = time.monotonic()
                wall = time.time()
                if wall - last_wall > 120:
                    raise RuntimeError("Host suspended or monitor interrupted for more than 120 seconds")
                last_wall = wall
                if (out / "stop").exists():
                    raise KeyboardInterrupt
                for label, child in (("Delta X", delta), ("YOLO", yolo)):
                    if child is not None and child.poll() is not None:
                        raise RuntimeError(f"{label} exited with code {child.returncode}")
                heartbeat = out / "frame-state.json"
                if heartbeat.exists():
                    state = json.loads(heartbeat.read_text())
                if state and yolo is None:
                    cmd = [sys.executable, "-B", str(adapter), "--host", "127.0.0.1", "--port",
                           str(state["port"]), "--model-path", str(model), "--device", args.device]
                    # The adapter prints every image. Discard stdout; retain bounded diagnostics in memory.
                    yolo = subprocess.Popen(cmd, cwd=out, env=env, stdout=subprocess.DEVNULL,
                                            stderr=subprocess.PIPE)
                    error_reader = Thread(target=collect_errors, args=(yolo.stderr, errors), daemon=True)
                    error_reader.start()
                    metadata["yolo_pid"] = yolo.pid
                advanced = state.get("frames", 0) > last_count
                if advanced:
                    progress = now
                    last_count = state["frames"]
                    if started is None and state["objects"] > 0:
                        started = now
                        metadata["inference_started_utc"] = utc()
                if now - progress > 90:
                    raise RuntimeError("No completed YOLO inference for 90 seconds")
                if started is None and now - startup > 120:
                    raise RuntimeError("No positive detection within 120 seconds")
                if started is not None:
                    elapsed = now - started
                    if not state["connected"]:
                        raise RuntimeError("YOLO disconnected during measurement")
                    if state["rejected"]:
                        raise RuntimeError(f"Vision reported {state['rejected']} failed previews")
                    finished = elapsed >= args.hours * 3600 and advanced
                    if now >= next_sample or finished:
                        d_rss, d_private = memory(delta.pid)
                        y_rss, y_private = memory(yolo.pid)
                        last_sample = {"utc": utc(), "elapsed_s": round(elapsed, 2), "frames": last_count,
                                       "objects": state["objects"], "delta_rss_mib": d_rss,
                                       "delta_private_mib": d_private, "yolo_rss_mib": y_rss,
                                       "yolo_private_mib": y_private}
                        if writer is None:
                            writer = csv.DictWriter(file, fieldnames=list(last_sample))
                            writer.writeheader()
                        writer.writerow(last_sample)
                        file.flush()
                        save(status, {**metadata, "state": "running", "latest": last_sample})
                        next_sample = now + args.sample_seconds
                    if finished:
                        outcome, reason = "completed", "target duration reached"
                        break
                time.sleep(1)
    except KeyboardInterrupt:
        outcome, reason = "stopped", "stop requested"
    except Exception as exc:
        reason = str(exc)
    finally:
        # Stop acquisition before releasing the real model process.
        (out / "stop").touch()
        if delta is not None and delta.poll() is None:
            try:
                delta.wait(5)
            except subprocess.TimeoutExpired:
                stop(delta)
        stop(yolo)
        if error_reader is not None:
            error_reader.join(timeout=2)
        report = {**metadata, "state": outcome, "reason": reason, "finished_utc": utc(), "latest": last_sample}
        if outcome == "failed" and yolo is not None:
            report["yolo_diagnostics"] = list(errors)
        if outcome == "completed":
            with (out / "samples.csv").open(encoding="utf-8") as file:
                report["trend"] = trends(list(csv.DictReader(file)))
        save(out / "report.json", report)
        save(status, report)
    return 0 if outcome == "completed" else 1


if __name__ == "__main__":
    sys.exit(main())
