# GigE and USB3 Cameras in Delta X Software

## Supported backends

| Camera type | Software source | External runtime |
|---|---|---|
| UVC USB/USB3 webcam | `Webcam` | None |
| Phone browser over Wi-Fi | `Phone Camera` | Trusted HTTPS; [setup guide](phone-camera.md) |
| Hikrobot GigE Vision | `Industrial Camera` | Windows: Hikrobot MVS. macOS: Aravis 0.8 |
| Hikrobot USB3 Vision | `Industrial Camera` | Windows: Hikrobot MVS |
| Basler GigE Vision | `Industrial Camera` | Basler pylon |
| Basler USB3 Vision | `Industrial Camera` | Basler pylon |

MVS and pylon are optional. Delta X Software checks each runtime independently at startup. A missing pylon runtime does not disable Hikrobot support, and a missing MVS runtime does not disable Basler support. If neither runtime is installed, the application remains usable. An offline camera stays assigned to its detector profile; the application does not silently substitute a different camera.

## Using a UVC USB/USB3 camera

1. Open **Devices → Add device → USB camera**.
2. Select a device by its full camera name and click **Add**. Each row also shows
   the transport, available mode, capture backend and VID:PID or shortened
   identity when reported. Hover a row for the complete device ID.
3. Open its device row, set **Capture size** and **Target rate**, and choose **Connect**.
   Press Enter after editing a value. **Target rate** schedules captures; actual FPS
   depends on the camera, driver, and processing load. A camera with no saved
   rate starts at 10 FPS. For the capture size,
   **Auto** keeps the camera driver's default instead of forcing its highest
   resolution. **Connected** appears only after the first frame arrives.
4. Click **Use in Vision**, or select the same camera in the **Vision** toolbar and
   start the preview. Choosing a camera does not open or
   close the device. USB and phone inputs share one local connection slot:
   disconnect the previous local camera before connecting a different one.

**Preview** and the single-frame capture button do not read an encoder or write
to the tracking list. Imported images and videos are always preview-only. To
track a live camera, choose the destination under **Send to**, calibrate the
input, and click **Start tracking**. For a tilted view of a flat conveyor, open
**Vision → Calibration → Calibrate XY…**, select **4-Point Planar** and capture an image. Click each
reference on the frozen processing image and enter the corresponding robot
XY in the same row. Drag a numbered marker to refine it. Once the references are
valid, click **Apply mapping**. For an optional check, enable **Check point**,
click an independent mark, and enter its measured XY or use **Record XY → Check**.
With the check enabled, apply after the error is within tolerance. Check additional independent points across
the conveyor before picking. Changing the effective resize, warp or crop
invalidates the calibration.

### Sample the object color

In **Vision**, use **Find Blobs** or **Find Circles** and open
**Filter**. The dialog freezes a processed camera frame. Drag a close box
around one entire representative object in **Source**; leave some background
visible around it. The filter learns the dominant color and measures the short
and long sides from the object's outline, not the drawn box. With **Match size**
on, **Mask** shows matching objects in white across the image, including rotated
objects outside the box. Objects of another color or size are black.

Check the mask on several objects under actual work lighting, then click
**Apply** to save the sample for the current detector preset. **Capture image**
refreshes the frame. **Manual controls** exposes HSV and the size tolerance
(±25% per side by default, with at least 2 pixels of leeway). Turn off
**Match size** to preview the color mask alone and retain the detector's
regular size controls. The measured size is in processed image pixels, not
millimeters. If camera placement, crop, perspective, or resize settings
change, take another sample. A different processed frame size suppresses
size-filtered detections until you re-sample or disable size matching. Use
even lighting and separate touching objects for a clear sample.

### Straighten a tilted image

In **Vision → Image → Perspective…**, click **Detect board**. Auto mode infers
the inner-corner counts of a standard chessboard and recognizes the Delta X
4×4 and 8×8 ChArUco layouts where OpenCV provides ArUco support. Confirm the
numbered outline before applying. If the board has moved, use **Refresh image**.
If Auto cannot find it, turn on **Specify size** for a standard chessboard, or
click four corners clockwise starting at top-left. The automatic rectangle
spans the outermost inner corners and assumes square cells. For four manually
placed points, set **Rectangle W/H** to the intended width divided by height.
Click **Apply** as soon as the outline and ratio are correct. To compare
**Original** and **Rectified** first, click **Preview**. The
four points define the transformation, not a crop boundary. The rectified image
fits the entire camera frame into the same output resolution, with black padding
where needed. **Crop Area** is a separate tool. If the camera is too steeply
tilted to fit a finite full frame, use a less tilted view.

Old saves retain their original framing until you apply again.
Use **Turn off** to return to the original view. Redo the camera-to-robot
calibration after changing the framing or turning off Perspective.

Use `Refresh` after connecting or disconnecting a camera while the selection
dialog is open. Camera indices are verified with OpenCV before they are shown,
so choosing an entry does not rely only on the operating system's device list.
On Windows, Delta X matches the saved hardware identity to the index of each
capture backend. It prefers Media Foundation, falls back to DirectShow for
the same camera, and attempts MJPEG for explicitly requested high-resolution
USB3 modes. The same USB interface is shown once. If it is present but
unavailable, close other apps using the camera and click **Refresh**.

## Using a GigE/USB3 Vision camera

1. On Windows install MVS for Hikrobot or pylon for Basler. On macOS use a build with the Aravis GigE plugin and grant Delta X Software Local Network access when prompted. Connect the powered camera and Mac to the same Ethernet subnet.
2. Restart Delta X Software.
3. For a saved camera, select its pill in **Devices**. For a new camera, select **+ → GigE / USB3 Vision camera**, then choose its serial number from the discovery list.
4. Click **Connect**. Live images appear below the button. **Pause** holds a frame, **Snapshot** saves the displayed frame as PNG, and **Expand** opens a larger view.
5. The caption reports the displayed image dimensions and measured preview FPS. Set the desired **Preview rate** in **Advanced**. Available **Image settings** depend on the connected camera and driver.
6. Select **Use in Vision** to assign the camera to the current detector and open its workspace.

## Calibration and Cell 3D

Lens profiles are saved by camera ID; planar mappings and Cell 3D coverage are
saved by detector profile and camera ID. **Geometry** displays its current
source. Confirm this label before solving a transform. A legacy planar transform
is reused only if its projected corners match the saved coverage for that camera.
If no verified mapping is available, recalibrate instead of reusing another
camera's measurements.

## Hardware setup

- GigE: place the NIC and camera on the same subnet, prefer a dedicated NIC, disable NIC power saving, and allow MVS or pylon through the firewall. The Hikrobot backend applies the recommended packet size when the driver supports it.
- USB3: use a direct USB3 port, a compliant cable, and avoid hubs shared with other high-bandwidth devices.
- Only one application may hold a camera in exclusive mode at a time.

## Diagnostics

The following project-scoped variables report availability:

- `Camera.Backends.UvcUsb.Available`
- `Camera.Backends.Industrial.Available`
- `Camera.Backends.Industrial.Status`

When an industrial runtime is unavailable, its Devices panel shows an explanation.
The saved camera stays offline and other camera sources remain available.
