# External detectors

Use your own Python, C++, C# or other TCP application on each Object Detector camera. This integration uses authenticated DXS1 and the same mapping, tracking, inspection, conveyor queues and G-Script bridge as built-in detectors. The older DXV1 Shared source integration remains available; see [legacy External Vision](external-vision.md).

## Configure a camera

1. Select a camera in **Object Detector**. In **Detect**, enable **External** to show its settings.
2. Select **Process app images** to use a Delta X camera, or **Send own detections** when your application owns the camera. Own mode selects the **External** source. Set its image width/height through **Devices → Cameras → Setup → Image**.
3. Open **Setup → Socket**, select **Read / Write** or **Full control**, and apply. Copy the current address/key. Applying access replaces the key and disconnects clients. Read only permits external status monitoring, but cannot publish detections.
4. Start the camera. Run your detector locally through **Executable / Arguments → Run**, or on a separate computer. Local Run supplies host, port, key and camera through environment variables; applications are never automatically executed when a project opens. Enable LAN access in Socket for a remote computer.
5. **Connection** checks whether a detector is bound to this camera. **Test** requests a reviewed frame: inspect boxes and pixel/mm coordinates in the preview and Objects table. Review cannot provide robot claims. Use **Resume** for normal acquisition after checking calibration.
6. **Log** shows the local process output. **Copy setup** copies the camera ID, mode and address without its key. **Stop** stops the camera and local process, invalidating pending results and claims.

External replaces built-in algorithms on the selected camera; other cameras are independent. One authenticated session may own several cameras, but each camera admits only one detector. A second owner is rejected. Stopping/removing/reconfiguring a camera, changing socket access, losing the connection or allowing results to expire invalidates current frame tickets. Rebind after a camera configuration change. The app never reuses an old detection frame as a new observation.

## Local Python example

Set **Executable** to your Python interpreter and **Arguments** to the full path of `script-example/socket-api/detector_example.py`. Browse buttons choose an executable or script. Paths with spaces must be quoted; arguments are passed without a shell.

The sample safely returns `[]` by default. For real OpenCV contour detection, install `opencv-python` and `numpy` in that interpreter and append `--blob`. Start with **Test** in Training mode. The SDK transport itself only uses Python's standard library.

The Run button sets:

| Environment variable | Value |
| --- | --- |
| `DELTAX_SOCKET_HOST` | This cell's socket bind address |
| `DELTAX_SOCKET_PORT` | This cell's socket port |
| `DELTAX_SOCKET_KEY` | Current access key; do not print or save it in the script |
| `DELTAX_CAMERA` | Selected camera ID |

For a remote detector, set those variables yourself and run the same sample. DXS1 is plain TCP; use a trusted private network or an SSH/VPN tunnel. See [Socket API](socket-api.md) for authentication/framing and connection limits.

## Process app images

```python
from external_detector import ExternalVision, decode_frame
import time

with ExternalVision.from_environment() as vision:
    while True:
        frame = vision.next_frame()
        if frame is None:
            time.sleep(0.02)
            continue
        image = decode_frame(frame)
        objects = my_algorithm(image)  # Convert to the schema below.
        vision.submit(frame, objects)
```

The image has already received the selected camera's lens/rotation/crop transforms. Do not apply them again. If your model resizes/letterboxes its input, convert its boxes, angles and pick points back to the received image's pixel space. The app applies camera mapping exactly once after receiving results.

Only one frame per camera may be outstanding. The app skips camera frames while inference is pending, preventing an unbounded queue. `next_frame()` returns `None` if no fresh request is available. A returned frame must have exactly one completion, including `objects:[]` when no part is present. Results older than 1000 ms from capture are rejected; reduce resolution, inference time or network latency if needed. JPEG must be at most 650000 bytes to fit the 1 MiB DXS1 frame. Oversize images are reported; resolution is not silently changed.

## Send own detections

```python
with ExternalVision.from_environment(mode="own") as vision:
    while True:
        frame = vision.begin_frame()  # Before triggering your camera.
        if frame is None:  # The app is still processing the previous result.
            time.sleep(0.02)
            continue
        image = capture_fresh_image()
        prepared = prepare_for_calibration(image)
        objects = my_algorithm(prepared)
        vision.submit(frame, objects, jpeg=encode_jpeg(prepared))
```

`begin_frame()` reserves a server-timed capture window. Trigger a fresh exposure after begin; do not send buffered/recorded frames for moving-belt operation. Prepared JPEG dimensions must match Camera setup exactly. Send pixel centres, box sizes, pick points and angles in that prepared image. Delta X applies mapping but does not apply lens/ROI/rotation a second time. Teach calibration using the same prepared images, then verify the encoder and conveyor-to-robot frames.

The timestamp is the server time immediately before external acquisition, not a hardware exposure timestamp. Trigger latency, buffering and network delay introduce position error on a moving conveyor. Measure that error and compensate through the cell's calibrated tracking delay; use hardware-synchronised capture when the application requires tighter accuracy. An arbitrary unsynchronised result push is deliberately rejected.

## Detection schema

```json
{
  "type": 0,
  "label": "spoon",
  "confidence": 0.95,
  "x": 320,
  "y": 240,
  "w": 80,
  "h": 25,
  "angle": 30,
  "angleAxial": false,
  "pickX": 335,
  "pickY": 240
}
```

Required: `type` (nonnegative integer), `x/y` (centre in pixels), positive `w/h`. Optional: `label`, `confidence` (0–1, default 1), `angle` (degrees), `angleAxial` (default true, 180-degree ambiguity), paired `pickX/pickY`, and `code` (decoded barcode/QR text, up to 4096 UTF-8 bytes) for traceability. Omitting angle marks orientation unavailable. A directed angle must be genuinely measured; do not set `angleAxial:false` for an ordinary axis-aligned box. External algorithms cannot assign official tracking UIDs or claim tokens. Maximum 300 objects/frame. All geometry must be finite and inside the image limits. Confidence filtering uses this camera's Confidence setting.

## TCP methods

Authenticate as described in Socket API, then call these methods with `camera` in params:

| Method | Additional params | Purpose |
| --- | --- | --- |
| `vision.external.status` | None; camera optional | Read connection, mode, revision, results, rejects and latency |
| `vision.external.bind` | `mode:"app"` or `"own"` | Exclusively bind this camera to your socket session |
| `vision.external.next` | None | Receive one processed JPEG frame in app mode |
| `vision.external.begin` | None | Reserve a capture window in own mode |
| `vision.external.submit` | `ticket`, `revision`, `frameId`, `objects`, optional own-mode `payload` | Submit a correlated result |
| `vision.external.unbind` | None | Release your camera binding |

`next/begin` return `available`, camera, ticket, revision, frameId, server capture time and Review state. App frames also contain width/height, `encoding:"jpg"` and Base64 `payload`. Preserve the returned strings without modification. Own submit payload is the prepared JPEG in Base64. Pixel coordinates are the only accepted coordinate space. The socket replay cache prevents a repeated request ID from repeating submission; a newly numbered duplicate submission is rejected because its ticket has already been consumed.

A successful submit means admitted to the camera worker, not a completed robot cycle. Read `visionread`/`visionwait` or camera variables for the processed result. Decode every TCP message completely; responses and events can interleave. The shipped synchronous client supports one outstanding request per connection. Use one connection per independent camera worker for concurrent inference.

## G-Script

Choose **External** in the automation setup's detector selector. Existing `visionRead`, `visionObject`, `visionWait`, `visionClaim`, `visionPick`, `visionRefresh`, `visionComplete` and `visionRelease` use the same camera ID, with `External` as the algorithm filter. Tracking confirmation, calibration, freshness, encoder synchronisation and ownership checks still apply. Test/Review results cannot be picked. See [Object Detector pick & place](object-detector-pick-place.md).

## Troubleshooting

| Symptom | Action |
| --- | --- |
| No detector bound | Start the camera, check address/key/access mode, then bind the exact camera ID |
| This camera already has a detector | Disconnect/unbind its existing detector |
| Script cannot start | Check Executable, quoted Arguments and interpreter dependencies; inspect Log |
| Result expired / waiting | Reduce latency below 1000 ms; rebind after configuration changes |
| Image dimensions mismatch | Return the configured own-mode prepared image size |
| Results accepted but no tracks/claim | Check Confidence, Track objects, confirmation frames, Live mode, mapping and claim filter External |
| Wrong placement on a conveyor | Verify prepared pixel mapping, trigger timing, encoder scale/direction, tracking delay and robot frame |
