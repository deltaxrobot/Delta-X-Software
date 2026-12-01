# Phone control

Web Control is a cell-scoped phone interface for Jog, I/O and saved programs. Each cell has its own access link and port. Use the link shown by the desktop; do not assume port 5000 or reuse a link from another cell.

## Pair a phone

1. Connect the phone and computer to the same trusted local network.
2. Select the cell and choose **Web Control**. The QR code opens immediately in **Operate** or from Setup's system bar. If several computer addresses appear, select the interface your phone can reach.
3. Scan with the phone camera, or use **Copy link** and open the complete link on the phone. **Open here** previews the page on the computer.
4. Check **Connected**, the cell name and the **Simulation** marker before enabling control.

Phone access starts off on every application restart. Opening **Web Control** enables it for the selected cell. Clear **Phone access** in the dialog to switch back to desktop-only access. Turning Phone access on or off or changing the computer address replaces the access key. **Reset access** invalidates existing links; pair again with the new QR code. Stop work before changing access: revoking a key does not stop a running job or a command already dispatched.

If the phone cannot connect, check the computer address, local firewall, guest Wi-Fi/client isolation, and whether the desktop is still running. When moving between networks, turn Phone access off and on to generate the correct address. The server uses HTTP on the local network; do not port-forward it or expose it to the Internet. Treat the full access link as a credential.

## Jog

1. Select **Robot** and enable **Enable control** while the cell is Ready.
2. Tap a **Step** preset and set **Speed**. Tap an axis button once for one step. Holding the button does not repeat; wait for the device response before the next tap.
3. Use **Refresh** to read position. Each jog reads the position again, waits for absolute-mode acknowledgement, sends one bounded move, and reads the final position.
4. **Home** requires a confirmation and waits for the robot's position report after homing.

XYZ are Cartesian coordinates in millimetres. W/U/V are individual joint angles in degrees; only configured axes appear. The step is limited to 10 and speed to 1–200. Desktop motion limits and the shared device-command queue also apply. Check coordinates and movement direction against the real machine during commissioning.

Jog keeps position, axis buttons, Step, Speed, Refresh, Home and Stop visible together on common phone screens. Landscape places settings beside the axis controls. Robots with extra joint axes use compact labelled minus/plus pairs. Touch targets stay at least 44 px in the verified 320–844 px layouts. Unusually small viewports, zoomed text or long error messages can still scroll; the page reserves the actual Stop bar height so controls remain reachable.

Control is unavailable during automation, recovery, a stopped/faulted cell, a busy command stream or lost/stale connectivity. Opening **Programs**, hiding the browser page, changing robot or losing the connection turns Enable control off. Reconnecting does not resend a move; enable control again after checking the cell. A timeout reports an unknown outcome instead of claiming success.

## I/O

Select the robot and enable control, then open **I/O**. Supported digital ports come from the configured robot model. Tap an output to switch it; an unknown output requires confirmation before switching on. **On / Off** records the last acknowledged command, not physical output readback. Releasing a gripper can release a held part; check the real tool/product state first.

Tap **Read** beside an input to request its actual response. A displayed value is the last read response and stays unchanged until the next read. Unsupported ports and failed commands report an error. The feeder simulation exposes D0 (gripper) and D1 (feeder); the conveyor-box simulation also exposes I0 (box sensor). Its robot has three axes.

## Programs

Create, review and save programs on the desktop first. In **Programs**, select the worker programs that form the job, choose **Start job**, and confirm the selection. Multiple selected workers use the same validation, saved-source, calibration and recovery checks as desktop Operate. The phone cannot bypass them. If programs change while the confirmation is open, starting is rejected: refresh and review the new selection.

After a stop, **Clear stop** appears above **Stop cell** on every phone tab. After a fault, check its cause and use **Clear fault**. Confirm the machine, tool and objects are safe. Then choose **Start job** for a new run from the beginning, or enable control to jog. If a transfer requires Recovery, choose **Review recovery** in desktop Operate or the Setup toolbar and record what happened before running again.

## Stop and connection loss

**Stop cell** remains at the bottom of every page and is available without enabling manual control, including while a command is pending. It requests the existing controlled stop for this cell. It is a software control, not the hardware emergency stop.

Closing the page, locking the phone or losing Wi-Fi does not stop an autonomous job. An offline phone cannot deliver Stop. Use the desktop or machine controls to stop when phone connectivity is unavailable. Never automatically repeat a command after an uncertain outcome.

## Compatibility and verification

The page has no CDN dependencies and supports current browsers with Fetch, AbortController and HTML dialog support. Layouts are designed for portrait and landscape phone screens, with large touch targets, zoom enabled and safe-area padding. Browser emulation and simulation verify software behavior; commission the final system on the customer's actual phone, network, firmware and machine before production.

The authenticated API accepts only typed control actions. It uses per-page action sequences, caches completed outcomes and rejects old or changed sequences to prevent network retries from dispatching the same action again. Cross-origin API requests are blocked. Legacy widget/G-Script remote control remains disabled unless its separate explicit legacy setting is enabled; the phone UI never uses it.
