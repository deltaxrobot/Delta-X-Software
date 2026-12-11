# External Vision (DXV2)

This guide explains how to use detections produced by an AI or vision process outside Delta X Software. In the application, select **Vision → Parts → External Script**, then click **?** to open this document.

Custom integrations upgrading from DXV1 must update the desktop and detector together. Python scripts can use the bundled `deltax_vision` module. Existing selections of the bundled YOLO, OpenCV and smoke-test scripts use the new protocol automatically.

## Load a YOLO model in Vision

1. Open the camera in **Vision** and set **Image → Crop** if needed.
2. Open **Parts**, choose **YOLO**, then click **Load model…** and select your trusted Ultralytics `.pt` file.
3. On first use, keep the computer online while Delta X downloads its private Python and inference libraries. **Model ready** means the selected model is connected. Its boxes appear on the processed camera image.
4. Adjust **Confidence** while watching the live image. Drag the slider or enter a percentage. Each box shows the model class and score. Solid green boxes pass. Dashed amber boxes marked **Below** are preview-only and never enter the detected list or tracking. The preview shows up to 12 below-threshold candidates scoring over 10%. The next image uses the new threshold. Each job remembers its setting (default 25%).
5. Click the model filename to replace it. A job remembers its model path across restarts. Keep the file available at that path or select it again if moved. Select the weights once on each computer and again if their contents change. After the runtime is installed, the same configuration can start offline.

Detection models return class, confidence and a box. Oriented models also return an angle. Head/tail pose models identify the two ends of a part and provide a directed heading when both landmarks are reliable. Generic pose and segmentation models can still provide object boxes. Classification-only models do not localize parts. This built-in mode runs on CPU and needs no user-supplied script. **External Script** remains available for custom processing.

## Train a model for part direction

Open **Vision → Parts → YOLO → Collect images…**. For a stationary setup, click **Capture frame**. For a moving conveyor, run the empty belt, then click **Learn empty belt**. Once ready, click **Start**, feed parts and click **Stop** when finished.

Label each visible part with its class, box, head and tail. Click **Export training kit…**, copy the folder to the GPU computer and follow its **README.md**. The trainer produces a **head-tail.pt** file to load back into the same YOLO panel. Validate the arrow on the same physical part at two orientations 180° apart before using its angle in a program. [Portable training guide](../script-example/yolo-training/README.md)

## 1. Supported data flow

1. Delta X captures an image from a webcam, USB3 camera, or GigE camera.
2. The configured intrinsic correction, resize, warp, and crop are applied.
3. Delta X sends a JPEG image to exactly one external detector over TCP/DXV2.
4. The detector returns results with the image's `frameId`, `requestId`, and `trackingId`.
5. The live view displays results automatically. Use **Start tracking** or an explicit G-Script capture request to feed tracking. **Freeze frame** holds the display only.
6. For tracking frames, image-space detections use the selected camera calibration, including a 4-point homography when present. Tracking then associates detections, compensates encoder motion, and assigns UIDs.

Do not use `#Blobs=...`, raw image v1, or `ImageJson` for new tracking cycles. Those formats remain only for manual compatibility and do not guarantee frame correlation.

## 2. Two-minute safe smoke test

Prerequisite: Python 3 is available in `PATH`. The default sample reports an empty object list and never creates synthetic robot coordinates.

1. Open a camera or load a test image in Vision. Pixel-space preview works before XY calibration.
2. Select **External Script**.
3. Keep the path `script-example/receive_image_json.py`.
4. Click **Play**. State should progress through `STARTING SCRIPT`, `SCRIPT RUNNING`, and `CONNECTED`.
5. Check the live image to verify the exchange without starting tracking.
6. Confirm that Activity increments `Frames sent` and `Results`, and latency appears in milliseconds.
7. Click Play again to stop.

You can also run the detector in a terminal:

```powershell
python script-example/receive_image_json.py --host 127.0.0.1 --port 8844
```

For protocol bench testing only, with robots disarmed, `--demo-boxes` deliberately returns two synthetic boxes:

```powershell
python script-example/receive_image_json.py --host 127.0.0.1 --port 8844 --demo-boxes --show-preview
```

## Write your own Python detector

Open **Vision → Parts → External Script → Open DXV2 examples**. Copy
`opencv_detect.py` into your project, choose that copy under **Detector script**
and select the Python interpreter where you installed OpenCV
(`python -m pip install opencv-python`). Press **Play**. The example finds light
parts on a dark background. Replace the body of `detect(image)` with your own
algorithm. Load reusable models once, outside the callback.

```python
from deltax_vision import axis_aligned_box, run_detector

def detect(image):
    boxes = my_model(image)  # Your adapter yields (class_id, cx, cy, width, height).
    return [axis_aligned_box(int(cls), float(cx), float(cy), float(w), float(h))
            for cls, cx, cy, w, h in boxes]

if __name__ == "__main__":
    run_detector(detect)
```

The callback receives a BGR image with its origin at the top left, after the
configured corrections and Crop. Return coordinates in those pixels. If your
model resizes or letterboxes its input, undo that step before returning boxes.
An empty list means the frame was processed successfully with no objects.
Let an inference failure raise an exception so a failed capture is reported.

Play makes the supplied `deltax_vision` module available even for scripts outside
the application folder. When launching manually, put `deltax_vision.py` beside
your script or add its directory to `PYTHONPATH`. Use the address and port shown
by Delta X. Choose either Play or a terminal launch for a given detector.

## 3. YOLOv8

Install dependencies into the Python interpreter configured in the UI:

```powershell
python -m pip install ultralytics opencv-python numpy
```

Run directly:

```powershell
python script-example/yolov8_detect.py --host 127.0.0.1 --port 8844 --model-path models/best.pt --confidence 0.35
```

Alternatively, select `script-example/yolov8_detect.py` with the folder button beside **Detector script**, then click Play. The UI supplies host and port arguments; the adapter uses `DELTAX_MODEL_PATH` if set, or searches for local weights. Supply your own weights if the model file is absent. If `python` is not in `PATH`, select `python.exe` in **Python executable**.

Missing Python, Ultralytics, OpenCV, or model files produce `SCRIPT ERROR/STOPPED`. The main Delta X process remains operational and does not load those AI libraries.

## 4. Integrating a custom detector

The detector may be written in Python, C#, C++, Node.js, or any TCP-capable IPC/PLC environment. It must:

1. Connect to the address and port displayed by Delta X.
2. Read the greeting `deltax\n`.
3. Send `ExternalVision DXV2\n`.
4. Wait for the framed `ready` acknowledgement before accepting images. A busy server sends a framed `error` and closes the connection.
5. For each `type=image` message, run inference once and send one reply. Return `type=objects` on success, including an empty list when the image contains no objects. See frame errors below for an inference failure.
6. Echo `frameId`, `requestId`, and `trackingId` without modification.

Only one detector may register at a time. A second client is rejected so two results cannot compete for one frame.

### 4.1 Image message from Delta X

```json
{
  "type": "image",
  "protocol": "DXV2",
  "schemaVersion": 2,
  "frameId": "41",
  "requestId": "9001",
  "trackingId": 0,
  "capturedAtMonotonicNs": "1287345000",
  "source": "Webcam",
  "encoding": "jpg",
  "width": 1280,
  "height": 720,
  "channels": 3
}
```

Built-in YOLO frames include `minConfidence` (0 to 1) for that image. Preview frames can also request a `previewConfidenceFloor`. The adapter returns up to 12 candidates between that floor and the acceptance threshold in a separate `previewRejected` array using the same object fields as `list`. Only `list` counts as detections. The standalone YOLO adapter uses its command-line threshold when `minConfidence` is absent.

Open **Vision → Parts → YOLO → Pick rules…**. Set the default and choose a pick point for each class in the loaded model. Class names are matched exactly. Rules belong to the current job and apply to subsequent captures. Older jobs with rectangle refinement enabled start with **Four edges + heading** as their default.

| Pick point | Measurement |
| --- | --- |
| Model center | Use the model box center and its available orientation. |
| Four edges + heading | Fit four edges and use two model landmarks to choose the forward direction. Requires an elongated rectangular part and a head–tail pose class. |
| Circle center | Fit the outer circular rim. Publish its center with no pick angle. |
| Hole center | Find one enclosed circular feature in the detected silhouette. Publish its center, outline the part, and retain the model orientation if available. Zero or multiple matching holes exclude the pick. |

The cross marks the pick point. A dashed outline with a reason identifies a skipped part. Accepted objects enter the same calibrated list from `detect()`; `readDetection()` returns `X`, `Y`, `Label` and `AngleKnown`. Check `AngleKnown` before using `A`. Apply perspective correction when the camera looks obliquely at a circular feature, and calibrate at the pick surface. A circular mark with the same appearance as an opening can also satisfy the hole rule.

YOLO image headers may carry `"pickRules":{"default":"model","classes":{"connector":"rectangle","washer":"circle","bracket":"hole"}}`. A correlated image-space reply may include up to 64 skipped candidates in `measurementRejected`, each with a short `reason`. These are display-only. An object may provide its measured perimeter as `outline` (3–128 image points) or its four fitted `corners`.

64-bit IDs are strings to preserve precision in JavaScript. For preview frames, `trackingId` is `-1` and `requestId` is `"0"`. Echo those values unchanged.

### 4.2 Detection result returned to Delta X

```json
{
  "type": "objects",
  "protocol": "DXV2",
  "schemaVersion": 2,
  "frameId": "41",
  "requestId": "9001",
  "trackingId": 0,
  "coordinateSpace": "image",
  "listName": "#Objects",
  "list": [
    {
      "type": 2,
      "label": "product-A",
      "confidence": 0.94,
      "externalId": "41:0",
      "x": 412.5,
      "y": 238.0,
      "z": 0.0,
      "w": 35.0,
      "h": 62.0,
      "angle": 17.0,
      "isPicked": false
    }
  ]
}
```

Required object fields are `type`, `x`, `y`, `w`, `h`, and `angle`. In image space, `angle` is in degrees clockwise from +X, `h` is the span along this axis and `w` the perpendicular span. For a horizontal/vertical rectangle use `axis_aligned_box`; it sets `angleKnown=false` so a detection list does not report a measured orientation. Older detectors that omit `angleKnown` retain the previous behavior. Optional fields are `angleKnown`, `z`, `isPicked`, `confidence`, `label`, and `externalId`. Confidence must be within `[0,1]`, and type must be a stable integer defined by the model. Label is for display and diagnostics; G-Script should filter on type. Tracking assigns the official UID and never uses `externalId` as ownership.

Head/tail pose models can add `"heading": {"tail": [u0, v0], "head": [u1, v1]}` to an image-space object. Both endpoints use the processed image's pixel coordinates. The directed angle follows the arrow from tail to head. A refined rectangle also supplies `corners`, an array of four `[u, v]` pixel coordinates in perimeter order. Vision draws this measured outline. A pose box with only `heading` retains its image-aligned bounds. Send `"heading": null` for an unresolved head or tail. Omit `heading` for standard boxes and OBBs. The built-in adapter requires each endpoint to score at least 0.50 and their separation to be at least two pixels.

In a calibrated detection list or tracking query, check both `AngleDirected` and `AngleKnown` before using `A` for a head-first placement. Calibration maps each endpoint, then measures the vector from tail to head in output XY. Zero points along +X, 90° along +Y, and 180° along −X. Tracking preserves the full turn for these objects. An uncertain head/tail observation reports `AngleDirected=true` and `AngleKnown=false`.

An empty list is a valid result and must be returned when no object is present:

```json
{"type":"objects","protocol":"DXV2","schemaVersion":2,"frameId":"41","requestId":"9001","trackingId":0,"coordinateSpace":"image","list":[]}
```

### 4.3 Framing and delivery

Each packet consists of three consecutive segments, with no separator after the JSON or the JPEG:

```text
DXV2 <jsonBytes> <binaryBytes>\n
<exactly jsonBytes of UTF-8 JSON><exactly binaryBytes of raw JPEG>
```

The header uses ASCII decimal byte counts separated by single spaces and ends in one LF (at most 128 bytes including LF). JSON is mandatory. Each segment is limited to 32 MiB. Only an image has a nonempty binary segment. For `ready`, `objects` and `error`, the binary length is zero. TCP may deliver a partial packet or several packets together. Read each declared length exactly. Every JSON object includes `"protocol":"DXV2"` and `"schemaVersion":2`. The image metadata above is followed immediately by JPEG bytes.

Delta X allows one image awaiting a reply per detector connection. Only a reply
with the outstanding `frameId`, `requestId` and `trackingId` can complete that
capture, once. A duplicate, a reply for another image, or a result after
cancellation is ignored and does not increment **Results**. The list may
contain at most 10,000 objects. Use decimal strings for both 64-bit IDs.

| Situation | Behavior |
|---|---|
| Camera idle | The Python adapter waits for the first byte of a frame. |
| Frame partly received | Once the first byte arrives, the Python SDK allows 5 seconds by default to receive the complete frame. |
| Inference takes too long | The desktop pipeline has a 4-second processing deadline from the start of the job. After expiry, the old result is discarded. New captures report that the worker is busy until it replies or disconnects. |
| Worker stops responding | After 10 seconds from sending an unanswered image, the desktop closes that detector connection. |
| Connection lost | The YOLO adapter reconnects (2-second retry delay by default) with the loaded model. The new session starts without pending images or replayed results. |
| Protocol or model error | YOLO exits with a diagnostic on stderr. Correct the script, model or version, then press Play again. |

### 4.4 Frame errors

When inference fails, return a correlated error for that image. Use a nonempty `message` (at most
1,024 UTF-16 code units). This fails the capture so G-Script can distinguish
inference failure from a successful empty result.

```json
{"type":"error","protocol":"DXV2","schemaVersion":2,"frameId":"41","requestId":"9001","trackingId":0,"message":"Model input rejected"}
```

The YOLO adapter and the Python callback runner handle this for exceptions raised inside
`client.inference(frame)`.

## 5. Coordinate spaces and calibration

- `coordinateSpace: "image"`: `x,y,w,h` are pixels in the exact DXV2 image. Delta X applies the camera mapping to conveyor coordinates. This is recommended.
- `coordinateSpace: "conveyor"`: the detector has already calibrated the result into conveyor millimetres. Delta X does not map it again.
- `coordinateSpace: "world"`: treated as calibrated real-world data.

Do not change resolution, resize, warp, crop, or distortion correction after camera mapping. A change invalidates the calibration and requires recalibration.

Verify the angle convention with parts at 0, 45, and 90 degrees. Bounding boxes commonly have 180-degree periodicity. If the camera mapping mirrors the image, verify angle sign before enabling robot motion.

## 6. G-Script and tracking

Use the frame-correlated blocking primitive:

```gcode
M98 PcaptureAndDetect(0, 3000)
```

Never use a fixed delay to guess that inference has completed. `PcaptureAndDetect` resumes only after tracking emits `FrameReady`. A disconnected detector, timeout, or mismatched metadata returns `VisionError`.

For a one-frame [Detector Tools list](detector-tools.md), `detect(profile, list)`
uses a nonzero `requestId` and `trackingId = -3`. Echo both IDs unchanged and
return `coordinateSpace: "image"` so the desktop app can apply calibrated XY.
This does not update a tracking worker.

After commit, each object exposes:

- `.Type`, `.X`, `.Y`, `.Z`, `.W`, `.L`, `.A`, `.UID`
- `.Confidence`, `.Label`, `.ExternalId`
- `.Confirmed`, `.HitCount`, `.MissedFrames`, `.State`

The robot must claim an object through the tracking primitive before picking it. Never use `externalId` as an ownership key.

## 7. Status and troubleshooting

| State | Meaning and action |
|---|---|
| `NOT CONNECTED` | No detector is registered. Check host, port, firewall, and script. |
| `SCRIPT RUNNING` | Python is running but may not have registered its socket. Inspect stderr. |
| `CONNECTED` | A DXV2 detector is registered. Inspect Activity during capture. |
| `PROTOCOL ERROR` | JSON, framing, data types, or correlation metadata are invalid. |
| `STALE RESULT IGNORED` | A late or mismatched result was excluded from tracking. |
| `SCRIPT ERROR/STOPPED` | Python, a dependency, the model, or the detector process failed. |

Quick checks:

- `Frames sent` increases but `Results` does not: inference is stalled/slow or the detector is not returning empty lists.
- Latency grows continuously: reduce image size/ROI, use acceleration, or reduce capture frequency.
- `Camera mapping has not been calibrated`: calibrate image-to-conveyor mapping or return genuinely calibrated `coordinateSpace: conveyor` data.
- `Another External Vision detector is already active`: stop the previous client.
- The script works in a terminal but Play fails: select the correct Python executable or add it to `PATH`.

## 8. Operational safety

1. Begin with empty results and disarmed robots.
2. Test synthetic or sample parts at low conveyor speed with a restricted claim zone.
3. Permit only `Confirmed=true` objects above the process confidence threshold.
4. Stop assigning work when the camera, encoder, mapping, or detector is unavailable. Never reuse an old frame result.
5. The server binds `127.0.0.1` by default. For a detector on another computer, enable `Network/AllowLanControl` only on a trusted, firewalled machine network.
6. DXV2 is plain TCP without TLS or token authentication. Do not expose it directly to the Internet. Legacy remote G-Script, event, and variable-write operations remain disabled independently of the DXV2 detection path.
