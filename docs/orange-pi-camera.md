# Orange Pi camera preview

Delta X Software can display the Hikrobot camera already owned by the Orange Pi
core. Select **Orange Pi Camera** in Image Provider, click **Load Camera**, and
enter `http://192.168.50.69:54321` (or the current core server address). The source
starts displaying cached original JPEG images after the first valid response.
The last address is remembered. Use **Stop Camera** to disconnect and **Load
Camera** to reconnect. Acquisition controls pause/resume polling locally; they
do not start or stop the physical camera on the Orange Pi.

The Mac and Orange Pi must be able to reach each other over the LAN. The core
must already have an original image. This source does not initialize the camera
or change its trigger, exposure, interval, robot, conveyor, or save-image state.
No Hikrobot SDK is needed on the Mac, and the Mac does not compete for the
camera's exclusive hardware connection.

## Scope and image freshness

This source is **view only**. The server returns its last cached original image,
without a frame ID, exposure timestamp, or request ID. Multiple requests may
return the same exposure; a responsive connection does not prove the camera is
still exposing new frames. The UI's `Camera.UpdatedAt` is the local receipt time,
not the camera exposure time. `Camera.State` is `PREVIEW_ONLY` while receiving.

Remote previews bypass the local detection, calibration, tracking and encoder
snapshot pipeline. `CaptureAndDetect` fails explicitly for this source. Image
width/height controls do not resize or configure the remote camera. Existing
Webcam, Phone Camera, Images, Video and Industrial Camera paths remain available.

Supporting synchronized robot picking later requires a separate server contract
with capture correlation, exposure timestamps and matching encoder data. Do not
infer that contract from these preview images.

## Transport and failure behavior

`OrangePiCameraClient` uses the existing Qt Network dependency:

- Engine.IO v4 HTTP polling at `/socket.io/`, Socket.IO namespace `/nextjs`.
- The only application event sent is `get_original_image` with an empty string.
- `original_image` must contain `{ "image": "<base64 JPEG>" }`.
- Namespace join and Engine.IO heartbeat pong are the only other outbound packets.
- Other events, including processed `detected_image` broadcasts, are ignored.
- One poll, one POST, and one image request can be in flight. Preview ticks coalesce.
- Connection timeout: 8 seconds; image/POST timeout: 5 seconds; heartbeat timeout
  follows the server handshake. The UI has a final 10-second open timeout.
- Responses are capped at 16 MiB, JPEG data at 8 MiB, and decoded images at
  16 megapixels (maximum 8192 pixels per dimension).
- Invalid images, HTTP errors, disconnects and timeouts stop the session. The UI
  clears the preview and offers reconnect via Load Camera. There is no automatic
  camera restart or unbounded reconnect loop.
- Switching source aborts pending HTTP requests and discards stale callbacks.
  Server sessions left by an aborted poll expire through the server heartbeat.

The adapter deliberately does not emit `request_camera_image`, which changes
shared capture/save flags in the existing core. It does not claim correlation
between a request and an `original_image` broadcast from another client.

Protocol references: [Engine.IO v4](https://socket.io/docs/v4/engine-io-protocol/)
and [Socket.IO](https://socket.io/docs/v4/socket-io-protocol/).

## Validation

Run the deterministic transport and camera-source isolation tests:

```sh
python tools/run-tests.py --test orange_pi_camera --test phone_camera --test vision_pipeline
```

The new suite exercises namespace connection, JPEG decode, heartbeat, request
coalescing, unsolicited frames, invalid/oversized data, timeouts, reconnect,
stale source callbacks, and rejection of robot-correlated capture requests.
Switching back to local image input must still produce the normal pipeline frame
and encoder-snapshot signal.

A hardware check is opt-in and only reads cached images. It creates the actual
`Camera` object on its worker thread, verifies at least five previews, and asserts
that no local detector or industrial-camera capture signals were emitted:

```sh
DELTAX_ORANGE_PI_TEST_URL=http://192.168.50.69:54321 \
  path/to/tst_orange_pi_camera liveReadOnly
```
